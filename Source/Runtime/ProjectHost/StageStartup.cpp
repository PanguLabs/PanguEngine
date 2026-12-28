#include "StageStartup.h"

#include "Deployment/Catalog.h"
#include "Deployment/CatalogSet.h"
#include "Deployment/Entry.h"
#include "Deployment/FileSource.h"
#include "Deployment/MemberPath.h"
#include "Deployment/RecipeEnvelope.h"
#include "GameInputAssets.h"
#include "GameSceneRecipe.h"
#include "ProjectSelection.h"

#include <Error.h>
#include <ModuleError.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>

namespace pg::project
{
namespace
{
using namespace deployment;
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr std::string_view kGameMount = "/Game/";
constexpr std::string_view kLegacySceneSuffix = ".scene.json";
constexpr std::string_view kLegacySceneExtension = ".json";

[[nodiscard]] std::string Describe(const DeploymentError& error)
{
    return std::format("{}: {} (reason={})", error.Field, error.Member, std::to_underlying(error.Code));
}

[[nodiscard]] std::unexpected<Error> Fail(std::string& diagnostic, std::string message)
{
    diagnostic = std::move(message);
    return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
}

[[nodiscard]] std::string AssetKey(const CatalogProduct& product)
{
    return product.Key ? *product.Key : "asset:" + product.Id.Asset + "/" + std::to_string(product.Id.SubId);
}

[[nodiscard]] Result<Json> ReadEnvelope(const DeploymentView& view, const CatalogProduct& product,
                                        std::string_view magic, std::size_t depth, std::uint64_t maxBytes,
                                        std::string& diagnostic)
{
    const BlockKey key{.Owner = product.Id, .Kind = BlockKind::kMain};
    const auto block = view.Index.Blocks.find(key);
    if (block == view.Index.Blocks.end() || block->second.Member.Size > maxBytes)
    {
        return Fail(diagnostic, product.Member + ": Recipe 成员缺失或超过长度上限");
    }
    const auto bytes = ReadBlock(view, key);
    if (!bytes)
    {
        return Fail(diagnostic, product.Member + ": " + Describe(bytes.error()));
    }
    if (!recipe::HasRecipeEnvelope(*bytes, depth))
    {
        return Fail(diagnostic, product.Member + ": 无效的 Recipe 封套");
    }
    // CBOR 解析器从 char 视图读取二进制内容，避免依赖 std::byte 的 char_traits。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view binary{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    auto wire = Json::from_cbor(binary, true, false);
    if (!wire.is_array() || wire.size() != 4U || !wire.at(0).is_string() ||
        wire.at(0).get_ref<const std::string&>() != magic || !wire.at(1).is_number_unsigned() ||
        wire.at(1) != recipe::kVersion)
    {
        return Fail(diagnostic, product.Member + ": 无效的 Recipe 封套或版本");
    }
    return wire;
}

using Resource = std::tuple<ProductKey, std::string_view, std::string_view, std::string_view>;
using Resources = std::map<Resource, std::size_t>;

[[nodiscard]] std::string_view KindName(recipe::ResourceKind kind)
{
    switch (kind)
    {
    case recipe::ResourceKind::kMaterial:
        return "Material";
    case recipe::ResourceKind::kMesh:
        return "Mesh";
    case recipe::ResourceKind::kTexture:
        return "Texture";
    }
    return {};
}

[[nodiscard]] std::optional<Resource> ReadResource(const Json& row)
{
    if (!row.is_array() || row.size() != 6U || !row.at(0).is_string() || !row.at(1).is_number_unsigned() ||
        !row.at(2).is_number_unsigned() || !row.at(3).is_number_unsigned() || !row.at(4).is_number_unsigned() ||
        !row.at(5).is_number_unsigned() || row.at(5) != 0U)
    {
        return {};
    }
    const auto subId = row.at(1).get<std::uint64_t>();
    const auto kindValue = row.at(2).get<std::uint64_t>();
    if (!std::in_range<std::uint32_t>(subId) || !std::in_range<std::uint8_t>(kindValue) || row.at(3) > 1U ||
        row.at(4) > 1U)
    {
        return {};
    }
    const auto kind = KindName(static_cast<recipe::ResourceKind>(kindValue));
    if (kind.empty())
    {
        return {};
    }
    return Resource{
        ProductKey{.Asset = row.at(0).get_ref<const std::string&>(), .SubId = static_cast<std::uint32_t>(subId)}, kind,
        row.at(3) == 0U ? "Hard" : "Soft", row.at(4) == 0U ? "Local" : "External"};
}

[[nodiscard]] Resource Reference(const CatalogDependency& edge)
{
    return {edge.Id, edge.Kind, edge.Load, edge.Location};
}

[[nodiscard]] Result<std::string> ReadMaterial(const DeploymentView& view, const CatalogProduct& material,
                                               std::string& diagnostic)
{
    if (material.Encoding != "material-recipe" || material.EncodingVersion != recipe::kVersion ||
        material.Dependencies.size() != 1U)
    {
        return Fail(diagnostic, material.Member + ": Game 启动需要 v1 单纹理材质");
    }
    constexpr std::uint64_t kMaxMaterialBytes = 256;
    const auto wire = ReadEnvelope(view, material, recipe::kMaterialMagic, 2, kMaxMaterialBytes, diagnostic);
    if (!wire)
    {
        return std::unexpected(wire.error());
    }
    const auto texture = ReadResource(wire->at(3));
    const auto& edge = material.Dependencies.front();
    if (wire->at(2) != material.Id.Asset || !texture || edge.Kind != "Texture" || *texture != Reference(edge))
    {
        return Fail(diagnostic, material.Member + ": 材质纹理与目录依赖不一致");
    }
    const auto found = view.Index.Products.find(edge.Id);
    if (found == view.Index.Products.end())
    {
        return Fail(diagnostic, material.Member + ": 材质纹理未安装");
    }
    return AssetKey(found->second.Product);
}

[[nodiscard]] Result<std::string> FindResource(const DeploymentView& view, const Resource& resource,
                                               Resources& dependencies, std::map<ProductKey, std::string>& materialKeys,
                                               std::string& diagnostic)
{
    const auto match = dependencies.find(resource);
    if (match == dependencies.end() || match->second == 0)
    {
        return Fail(diagnostic, "场景资源与目录依赖不一致");
    }
    --match->second;
    const auto& id = std::get<0>(resource);
    const auto kind = std::get<1>(resource);
    const auto found = view.Index.Products.find(id);
    if (found == view.Index.Products.end())
    {
        return Fail(diagnostic, "场景资源未安装: " + id.Asset);
    }
    if (kind == "Material")
    {
        auto cached = materialKeys.find(id);
        if (cached == materialKeys.end())
        {
            auto key = ReadMaterial(view, found->second.Product, diagnostic);
            if (!key)
            {
                return std::unexpected(key.error());
            }
            cached = materialKeys.emplace(id, std::move(*key)).first;
        }
        return cached->second;
    }
    return AssetKey(found->second.Product);
}

[[nodiscard]] Status BindResources(const DeploymentView& view, const CatalogProduct& product, const Json& rows,
                                   scene::SceneRecipe& decoded, std::string& diagnostic)
{
    Resources dependencies;
    for (const auto& edge : product.Dependencies)
    {
        ++dependencies[Reference(edge)];
    }
    std::map<ProductKey, std::string> materialKeys;
    std::size_t next{};
    for (auto& instance : decoded.Instances)
    {
        for (auto& node : instance.Nodes)
        {
            for (auto& component : node.Components)
            {
                for (auto& field : component.Fields)
                {
                    auto* token = std::get_if<scene::ResourceKey>(&field.Data);
                    if (token == nullptr)
                    {
                        continue;
                    }
                    if (next >= rows.size() || token->Value != std::to_string(next))
                    {
                        return Fail(diagnostic, "场景资源令牌与 Recipe 不一致");
                    }
                    const auto& row = rows.at(next++);
                    const auto resource = ReadResource(row);
                    if (!resource ||
                        (component.Id == scene::kSceneRenderableComponent &&
                         ((field.Id == scene::kSceneMeshField && std::get<1>(*resource) != "Mesh") ||
                          (field.Id == scene::kSceneMaterialField && std::get<1>(*resource) != "Material"))))
                    {
                        return Fail(diagnostic, "场景资源种类与字段不一致");
                    }
                    auto key = FindResource(view, *resource, dependencies, materialKeys, diagnostic);
                    if (!key)
                    {
                        return std::unexpected(key.error());
                    }
                    token->Value = std::move(*key);
                }
            }
        }
    }
    if (next != rows.size())
    {
        return Fail(diagnostic, "场景 Recipe 包含未绑定的资源");
    }
    return {};
}

[[nodiscard]] Result<std::optional<scene::SceneRecipe>> ReadScene(const DeploymentView& view, std::string_view selected,
                                                                  std::string& diagnostic)
{
    if (selected.empty())
    {
        return std::nullopt;
    }
    const bool virtualKey = selected.starts_with('/');
    const auto name = virtualKey ? selected.substr(1) : selected;
    const auto folded = MemberKey(name);
    if (!folded)
    {
        return std::nullopt;
    }
    // 旧桌面场景键相对于项目的 Assets 根。显式虚拟键保留原来的挂载选择。
    auto found = virtualKey ? view.Index.VirtualKeys.end() : view.Index.VirtualKeys.find("/game/" + *folded);
    if (found == view.Index.VirtualKeys.end())
    {
        found = view.Index.VirtualKeys.find("/" + *folded);
    }
    if (found == view.Index.VirtualKeys.end() && !virtualKey && folded->ends_with(kLegacySceneSuffix))
    {
        const auto native = folded->substr(0, folded->size() - kLegacySceneExtension.size());
        found = view.Index.VirtualKeys.find("/game/" + native);
    }
    if (found == view.Index.VirtualKeys.end())
    {
        return std::nullopt;
    }
    const auto& indexed = view.Index.Products.at(found->second);
    const auto& product = indexed.Product;
    if (product.Kind != "Scene")
    {
        return std::nullopt;
    }
    if (product.Encoding != "scene-recipe" || product.EncodingVersion != recipe::kVersion ||
        !product.Member.ends_with(".recipe"))
    {
        return Fail(diagnostic, product.Member + ": 无效的场景 Recipe 格式或版本");
    }
    constexpr std::uint64_t kEnvelopeBytes = 128;
    constexpr std::uint64_t kResourceRowBytes = 128;
    auto wire = ReadEnvelope(
        view, product, recipe::kSceneMagic, 3,
        scene::kMaxSceneRecipeBytes + kEnvelopeBytes + (kResourceRowBytes * product.Dependencies.size()), diagnostic);
    if (!wire)
    {
        return std::unexpected(wire.error());
    }
    if (!wire->at(2).is_string() || !wire->at(3).is_array() || wire->at(3).size() != product.Dependencies.size())
    {
        return Fail(diagnostic, product.Member + ": 场景 Recipe 与目录依赖数量不一致");
    }
    const std::map<std::string, std::string> sceneFile{
        {std::string{selected}, BlockMemberPath(view.Entry.Catalogs.at(indexed.CatalogOrdinal), product.Member)},
    };
    auto decoded = ReadGameSceneRecipe(sceneFile, selected, [&](const std::string&) -> Result<std::string>
                                       { return std::move(wire->at(2).get_ref<std::string&>()); });
    if (!decoded)
    {
        diagnostic = product.Member + ": 无法解码场景 Recipe";
        return std::unexpected(decoded.error());
    }
    const auto root = scene::ParseAssetId(product.Id.Asset);
    if (!*decoded || (*decoded)->Instances.empty() || !root || (*decoded)->Instances.front().Asset != *root)
    {
        return Fail(diagnostic, product.Member + ": 场景 Recipe 与目录的根身份不一致");
    }
    if (const auto bound = BindResources(view, product, wire->at(3), **decoded, diagnostic); !bound)
    {
        diagnostic = product.Member + ": " + diagnostic;
        return std::unexpected(bound.error());
    }
    return decoded;
}
} // namespace

Result<StageStartup> ReadStageStartup(DeploymentView view, std::string_view scene, std::string& diagnostic)
{
    diagnostic.clear();
    auto recipe = ReadScene(view, scene, diagnostic);
    if (!recipe)
    {
        return std::unexpected(recipe.error());
    }
    auto mappings = ReadGameInput(view, diagnostic);
    if (!mappings)
    {
        return std::unexpected(mappings.error());
    }
    std::map<std::string, std::string> files;
    for (const auto& [id, indexed] : view.Index.Products)
    {
        const auto& product = indexed.Product;
        if (!product.Key && product.Kind != "Mesh" && product.Kind != "Texture")
        {
            continue;
        }
        auto member = BlockMemberPath(view.Entry.Catalogs.at(indexed.CatalogOrdinal), product.Member);
        if (product.Key && product.Key->starts_with(kGameMount))
        {
            const auto key = product.Key->substr(kGameMount.size());
            files.emplace(key, member);
            if (product.Kind == "Scene" && key.ends_with(".scene"))
            {
                auto alias = key;
                alias.append(kLegacySceneExtension);
                files.emplace(std::move(alias), member);
            }
        }
        files.emplace(AssetKey(product), std::move(member));
    }
    auto assetRoot = view.Entry.Root;
    auto window = view.Entry.Startup.Window;
    return StageStartup{
        .View = std::move(view),
        .Recipe = std::move(*recipe),
        .Mappings = std::move(*mappings),
        .Window = std::move(window),
        .AssetRoot = std::move(assetRoot),
        .AssetFiles = std::move(files),
    };
}

Result<StageStartup> OpenStageStartup(const fs::path& root, const DeploymentRequest& request, Layout layout,
                                      std::string_view scene, std::string& diagnostic)
{
    if (request.Entry != kEntryName)
    {
        return Fail(diagnostic, "不支持的 Stage 入口: " + request.Entry);
    }
    std::error_code error;
    const auto absolute = fs::absolute(root, error);
    if (error)
    {
        return Fail(diagnostic, "无法定位 Stage 部署根: " + error.message());
    }
    auto source = OpenFiles(absolute);
    if (!source)
    {
        return Fail(diagnostic, Describe(source.error()));
    }
    auto view = OpenDeployment(std::move(*source), request.Identity, layout);
    if (!view)
    {
        return Fail(diagnostic, Describe(view.error()));
    }
    auto startup = ReadStageStartup(std::move(*view), scene, diagnostic);
    if (startup)
    {
        const auto relative = fs::path{std::u8string{startup->AssetRoot.begin(), startup->AssetRoot.end()}};
        const auto rendererRoot = (absolute / relative).generic_u8string();
        startup->AssetRoot.assign(rendererRoot.begin(), rendererRoot.end());
    }
    return startup;
}
} // namespace pg::project
