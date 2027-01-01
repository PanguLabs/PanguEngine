#include "StageStartup.h"

#include "Deployment/AssetSourceAdapter.h"
#include "Deployment/Catalog.h"
#include "Deployment/CatalogSet.h"
#include "Deployment/Entry.h"
#include "Deployment/FileSource.h"
#include "Deployment/MemberPath.h"
#include "Deployment/RecipeEnvelope.h"
#include "GameInputAssets.h"
#include "ProjectSelection.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <HostAssets.h>
#include <MappingAsset.h>
#include <SceneAsset.h>
#include <TaskError.h>
#include <memory>

#include <Error.h>
#include <ModuleError.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace pg::project
{
namespace
{
using namespace deployment;
namespace fs = std::filesystem;

constexpr std::string_view kGameMount = "/Game/";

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

[[nodiscard]] Result<Bytes> ReadEnvelope(const DeploymentView& view, const CatalogProduct& product,
                                         std::uint64_t maxBytes, std::string& diagnostic)
{
    const BlockKey key{.Owner = product.Id, .Kind = BlockKind::kMain};
    const auto block = view.Index.Blocks.find(key);
    if (block == view.Index.Blocks.end() || block->second.Member.Size > maxBytes)
    {
        return Fail(diagnostic, product.Member + ": Recipe 成员缺失或超过长度上限");
    }
    auto bytes = ReadBlock(view, key);
    if (!bytes)
    {
        return Fail(diagnostic, product.Member + ": " + Describe(bytes.error()));
    }
    return std::move(*bytes);
}

using Resource = std::tuple<ProductKey, std::string_view, std::string_view, std::string_view>;
using Resources = std::map<Resource, std::size_t>;

[[nodiscard]] Resource Reference(const recipe::Resource& resource)
{
    return {ProductKey{.Asset = std::string{resource.Asset}, .SubId = resource.SubId}, resource.Kind,
            resource.Soft ? "Soft" : "Hard", resource.External ? "External" : "Local"};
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
    const auto bytes = ReadEnvelope(view, material, recipe::kMaxMaterialBytes, diagnostic);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    const auto texture = recipe::ReadMaterial(*bytes, material.Id.Asset);
    const auto& edge = material.Dependencies.front();
    if (!texture || Reference(*texture) != Reference(edge))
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

[[nodiscard]] Status BindResources(const DeploymentView& view, const CatalogProduct& product, recipe::Wire rows,
                                   scene::SceneRecipe& decoded, std::string& diagnostic)
{
    Resources dependencies;
    for (const auto& edge : product.Dependencies)
    {
        ++dependencies[Reference(edge)];
    }
    std::map<ProductKey, std::string> materialKeys;
    const bool matched = scene::VisitSceneResources(
        decoded,
        [&](scene::ResourceKey& token, std::string_view expected)
        {
            const auto resource = recipe::ReadResource(rows);
            if (!resource || (!expected.empty() && resource->Kind != expected))
            {
                return false;
            }
            auto key = FindResource(view, Reference(*resource), dependencies, materialKeys, diagnostic);
            if (!key)
            {
                return false;
            }
            token.Value = std::move(*key);
            return true;
        });
    if (!matched || !rows.empty() ||
        !std::ranges::all_of(dependencies, [](const auto& item) { return item.second == 0; }))
    {
        return Fail(diagnostic, diagnostic.empty() ? "场景资源令牌、字段类型或目录依赖不一致" : diagnostic);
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
    const auto limit = recipe::SceneLimit(scene::kMaxSceneRecipeBytes, product.Dependencies.size());
    if (!limit)
    {
        return Fail(diagnostic, product.Member + ": 场景封套上限溢出");
    }
    const auto bytes = ReadEnvelope(view, product, *limit, diagnostic);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    recipe::Wire rows = *bytes;
    const auto body = recipe::ReadScene(rows, scene::kMaxSceneRecipeBytes, product.Dependencies.size());
    if (!body)
    {
        return Fail(diagnostic, product.Member + ": 无效的场景封套或依赖数量");
    }
    auto decoded = scene::DecodeRecipe(*body);
    if (!decoded)
    {
        return Fail(diagnostic, std::format("{}: invalid scene Recipe (reason={})", product.Member,
                                            std::to_underlying(decoded.error().Reason)));
    }
    const auto root = scene::ParseAssetId(product.Id.Asset);
    if (!root || scene::SceneRootAsset(*decoded) != *root)
    {
        return Fail(diagnostic, product.Member + ": 场景 Recipe 与目录的根身份不一致");
    }
    if (const auto bound = BindResources(view, product, rows, *decoded, diagnostic); !bound)
    {
        diagnostic = product.Member + ": " + diagnostic;
        return std::unexpected(bound.error());
    }
    return std::move(*decoded);
}
[[nodiscard]] std::map<std::string, std::string> ForgeFiles(const DeploymentView& view)
{
    std::map<std::string, std::string> files;
    for (const auto& [id, indexed] : view.Index.Products)
    {
        const auto& product = indexed.Product;
        if (product.Kind != "Mesh" && product.Kind != "Texture")
        {
            continue;
        }
        auto member = BlockMemberPath(view.Entry.Catalogs.at(indexed.CatalogOrdinal), product.Member);
        if (product.Key && product.Key->starts_with(kGameMount))
        {
            const auto key = product.Key->substr(kGameMount.size());
            files.emplace(key, member);
            // Catalog 已在所有域拒绝大小写折叠后的重复键。只恢复旧手写入口约定的目录拼写。
            if ((product.Kind == "Mesh" && key.starts_with("meshes/")) ||
                (product.Kind == "Texture" && key.starts_with("textures/")))
            {
                auto direct = key;
                direct.front() = product.Kind == "Mesh" ? 'M' : 'T';
                files.emplace(std::move(direct), member);
            }
        }
        files.emplace(AssetKey(product), std::move(member));
    }
    return files;
}

[[nodiscard]] const asset::ProductInfo* FindScene(const asset::AssetSource& source, std::string_view selected)
{
    if (selected.empty())
    {
        return nullptr;
    }
    const bool absolute = selected.starts_with('/');
    const std::string key = absolute ? std::string{selected} : std::string{kGameMount} + std::string{selected};
    const auto* found = source.FindKey(key);
    if (found == nullptr && !absolute)
    {
        found = source.FindKey("/" + std::string{selected});
    }
    return found != nullptr && found->Kind == "Scene" ? found : nullptr;
}

// 令牌只属于磁盘 Recipe。向 Game 投影副本，不改写已借用的场景。
[[nodiscard]] Status BindProducts(const ecs::SceneAsset& sceneAsset, scene::SceneRecipe& recipe,
                                  std::string& diagnostic)
{
    std::size_t next{};
    const auto bound = scene::VisitSceneResources(
        recipe,
        [&](scene::ResourceKey& token, std::string_view expected)
        {
            if (next >= sceneAsset.Resources.size() || token.Product)
            {
                return false;
            }
            const auto& resource = sceneAsset.Resources.at(next++);
            if (resource.Scope != asset::ReferenceScope::kRuntime || resource.Id.Asset == asset::AssetId{} ||
                resource.Kind.empty() || (!expected.empty() && resource.Kind != expected))
            {
                return false;
            }
            token.Value.clear();
            token.Product.emplace(scene::ResourceProduct{
                .Asset = resource.Id.Asset.Bytes,
                .SubId = resource.Id.SubId,
                .Kind = resource.Kind,
                .Load =
                    resource.Load == asset::LoadPolicy::kHard ? scene::ResourceLoad::kHard : scene::ResourceLoad::kSoft,
                .Location = resource.Location == asset::LocationPolicy::kLocal ? scene::ResourceLocation::kLocal
                                                                               : scene::ResourceLocation::kExternal,
            });
            return true;
        });
    if (!bound || next != sceneAsset.Resources.size())
    {
        return Fail(diagnostic, "场景资源令牌、产品或依赖不一致");
    }
    return {};
}

[[nodiscard]] Result<std::string> ForgeRoot(const fs::path& root, const DeploymentView& view, std::string& diagnostic)
{
    if (root.empty())
    {
        return view.Entry.Root;
    }
    std::error_code error;
    const auto absolute = fs::absolute(root, error);
    if (error)
    {
        return Fail(diagnostic, "无法定位 Stage 部署根: " + error.message());
    }
    const auto& name = view.Entry.Root;
    const auto path = (absolute / fs::path{std::u8string{name.begin(), name.end()}}).generic_u8string();
    return std::string{path.begin(), path.end()};
}

[[nodiscard]] Result<LoadedStage> LoadProducts(app::HostAssets& assets, const Startup& startup, std::string_view scene,
                                               std::string& diagnostic)
{
    LoadedStage loaded;
    if (auto status = LoadStageMappings(assets, startup, loaded, diagnostic); !status)
    {
        return std::unexpected(status.error());
    }
    const auto* selected = FindScene(assets.Source(), scene);
    if (selected == nullptr)
    {
        return loaded;
    }
    if (!selected->Member.ends_with(".recipe"))
    {
        return Fail(diagnostic, selected->Member + ": 无效的场景 Recipe 成员");
    }
    auto handle = asset::AssetRef<ecs::SceneAsset>(selected->Id).LoadSynchronous(assets.Manager());
    if (!handle)
    {
        diagnostic = std::format("{}: 场景加载失败 (code={})", selected->Member, handle.error().Code());
        return std::unexpected(handle.error());
    }
    const auto decoded = handle->Borrow();
    if (!decoded)
    {
        diagnostic = selected->Member + ": 无法借用场景";
        return std::unexpected(decoded.error());
    }
    loaded.Recipe = (*decoded)->Recipe;
    if (const auto bound = BindProducts(**decoded, *loaded.Recipe, diagnostic); !bound)
    {
        diagnostic = selected->Member + ": " + diagnostic;
        return std::unexpected(bound.error());
    }
    loaded.Scene = std::move(*handle);
    return loaded;
}

[[nodiscard]] Status AcquireDefaults(app::HostAssets& assets, const Startup& startup, std::string& diagnostic)
{
    if (!startup.RenderDefaults)
    {
        return {};
    }
    const auto& defaults = *startup.RenderDefaults;
    if (auto valid = ValidateRenderDefaults(defaults); !valid)
    {
        return Fail(diagnostic, Describe(valid.error()));
    }
    const auto role = [&](std::string_view name)
    {
        const auto found = defaults.Roles.find(name);
        return found == defaults.Roles.end() ? std::nullopt : ToProductId(found->second);
    };
    app::detail::DefaultSelection selection{
        .BaseColor = role("baseColor"),
        .Normal = role("normal"),
        .Geometry = role("geometry"),
        .ErrorMaterial = role("errorMaterial"),
        .OptionalTextures = {},
    };
    for (const auto& key : defaults.OptionalTextures)
    {
        const auto id = ToProductId(key);
        if (!id)
        {
            return Fail(diagnostic, "Stage 可选纹理身份无效");
        }
        selection.OptionalTextures.insert(*id);
    }
    return assets.AcquireRenderDefaults(selection, diagnostic);
}

[[nodiscard]] Result<StageSession> OpenSession(engine::EngineHost& host, DeploymentView view, std::string& diagnostic)
{
    auto fixed = std::make_shared<const DeploymentView>(std::move(view));
    auto source = MakeAssetSource(fixed);
    if (!source)
    {
        diagnostic = "Stage 资产目录接纳失败";
        return std::unexpected(source.error());
    }
    constexpr auto kStageBudget = 512ULL * 1024U * 1024U;
    auto assets = app::OpenHostAssets(host, std::move(*source), {.Resident = kStageBudget, .Soft = {}}, &diagnostic);
    if (!assets)
    {
        if (diagnostic.empty())
        {
            diagnostic = std::format("Stage 资产装配或输入索引校验失败 (code={})", assets.error().Code());
        }
        return std::unexpected(assets.error());
    }
    StageSession session;
    session.View = std::move(fixed);
    session.Assets = std::move(*assets);
    return session;
}
} // namespace

Result<LoadedStage> LoadStageStartup(app::HostAssets& assets, const Startup& startup, std::string_view scene,
                                     std::string& diagnostic)
{
    auto loaded = LoadProducts(assets, startup, scene, diagnostic);
    if (loaded)
    {
        if (const auto ready = AcquireDefaults(assets, startup, diagnostic); !ready)
        {
            return std::unexpected(ready.error());
        }
    }
    return loaded;
}

Result<StageSession> OpenStageAssets(engine::EngineHost& host, DeploymentView view, std::string& diagnostic)
{
    auto session = OpenSession(host, std::move(view), diagnostic);
    if (!session)
    {
        return session;
    }
    if (const auto ready = AcquireDefaults(*session->Assets, session->View->Entry.Startup, diagnostic); !ready)
    {
        return std::unexpected(ready.error());
    }
    session->Authoring = true;
    session->Assets->RecordStartup();
    return session;
}

Result<StageSession> StartStageSession(engine::EngineHost& host, DeploymentView view, std::string_view scene,
                                       const fs::path& root, std::string& diagnostic)
{
    auto session = OpenSession(host, std::move(view), diagnostic);
    if (!session)
    {
        return session;
    }
    auto loaded = LoadStageStartup(*session->Assets, session->View->Entry.Startup, scene, diagnostic);
    if (!loaded)
    {
        return std::unexpected(loaded.error());
    }
    auto rendererRoot = ForgeRoot(root, *session->View, diagnostic);
    if (!rendererRoot)
    {
        return std::unexpected(rendererRoot.error());
    }
    session->SelectedScene = scene;
    session->Loaded = std::move(*loaded);
    session->AssetRoot = std::move(*rendererRoot);
    session->AssetFiles = ForgeFiles(*session->View);
    session->Assets->RecordStartup();
    return session;
}

namespace
{
[[nodiscard]] bool SameStartupProduct(const asset::AssetSource& previous, const asset::AssetSource& next,
                                      asset::ProductId id)
{
    const auto* before = previous.FindProduct(id);
    const auto* after = next.FindProduct(id);
    const asset::ChunkId chunk{.Owner = id};
    return before != nullptr && after != nullptr && before->Kind == after->Kind &&
           before->Dependencies == after->Dependencies && before->Encoding == after->Encoding &&
           before->EncodingVersion == after->EncodingVersion && before->RecipeDigest == after->RecipeDigest &&
           before->BlockSize == after->BlockSize && previous.FindChunk(chunk)->Sha256 == next.FindChunk(chunk)->Sha256;
}

[[nodiscard]] Result<asset::AssetSource> RefreshCatalog(const StageSession& session,
                                                        const std::shared_ptr<const DeploymentView>& view)
{
    const auto invalid = std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidSource));
    const auto& initial = session.View->Entry;
    const auto& proposal = view->Entry;
    const auto& startup = proposal.Startup;
    // InputManifestHash 覆盖整轮 Cook，单独更新纹理也会变化。只固定布局，输入系统的索引和映射在下方单独校验。
    if (startup.RenderDefaults != initial.Startup.RenderDefaults || proposal.Identity != initial.Identity ||
        startup.Window != initial.Startup.Window ||
        proposal.InputManifestHash.has_value() != initial.InputManifestHash.has_value() ||
        (!session.Authoring &&
         (startup.Mappings != initial.Startup.Mappings ||
          !std::ranges::equal(startup.InitialMappings, initial.Startup.InitialMappings,
                              [](const auto& left, const auto& right)
                              { return left.Id == right.Id && left.Priority == right.Priority; }))))
    {
        return invalid;
    }
    auto source = MakeAssetSource(view);
    if (!source)
    {
        return std::unexpected(source.error());
    }
    const auto& previous = session.Assets->Source();
    const auto* oldScene = FindScene(previous, session.SelectedScene);
    const auto* newScene = FindScene(*source, session.SelectedScene);
    if ((oldScene == nullptr) != (newScene == nullptr) ||
        (oldScene != nullptr && (oldScene->Id != newScene->Id || !newScene->Member.ends_with(".recipe") ||
                                 !SameStartupProduct(previous, *source, oldScene->Id))))
    {
        return invalid;
    }

    std::vector<input::MappingMember> members;
    if (!startup.Mappings.empty())
    {
        const BlockKey index{.Owner = Package{}, .Kind = BlockKind::kInputIndex};
        auto bytes = ReadBlock(*view, index);
        if (!bytes)
        {
            return invalid;
        }
        std::string diagnostic;
        auto checked = input::ValidateCookedIndex(*bytes, startup.Mappings, startup.InitialMappings, diagnostic);
        if (!checked)
        {
            return std::unexpected(checked.error());
        }
        members = std::move(*checked);
    }
    auto bound = input::BindMappingIndex(*source, members);
    if (!bound || session.Authoring)
    {
        return bound;
    }
    for (const auto& member : members)
    {
        const asset::ProductId id{.Asset = std::bit_cast<asset::AssetId>(member.Id)};
        if (!SameStartupProduct(previous, *bound, id))
        {
            return invalid;
        }
    }
    return bound;
}
} // namespace

bool StageSession::RequiresSceneShaders() const noexcept
{
    if (!Loaded.Recipe)
    {
        return false;
    }
    for (const auto& instance : Loaded.Recipe->Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            if (std::ranges::contains(node.Components, scene::kSceneRenderableComponent, &scene::ComponentRecipe::Id))
            {
                return true;
            }
        }
    }
    return false;
}

Status StageSession::Refresh(DeploymentView view, asset::UpdateReason reason)
{
    asset::UpdateReport report;
    return Refresh(std::move(view), reason, report, {});
}

Status StageSession::Refresh(DeploymentView view, asset::UpdateReason reason, asset::UpdateReport& report,
                             const std::function<bool()>& current)
{
    report = {};
    if (Owner != std::this_thread::get_id())
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    if (!Assets || !View)
    {
        return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidHandle));
    }
    auto fixed = std::make_shared<const DeploymentView>(std::move(view));
    auto catalog = RefreshCatalog(*this, fixed);
    if (!catalog)
    {
        return std::unexpected(catalog.error());
    }
    auto& manager = Assets->Manager();
    auto ticket = manager.PrepareUpdate(*catalog, reason, report);
    if (!ticket)
    {
        return std::unexpected(ticket.error());
    }
    if (current && !current())
    {
        const auto aborted = manager.AbortUpdate(*ticket);
        return aborted ? Status{std::unexpected(asset::MakeAssetError(asset::AssetError::kCancelled))} : aborted;
    }
    const auto committed = manager.CommitUpdate(*ticket, report);
    // 部分提交仍可能切换目录。保留最新参与批次，旧读取器由拒绝组及在途读取独立保护。
    if (Assets->UsesCatalog(*catalog))
    {
        View = std::move(fixed);
    }
    // 带交付校验的调用者逐组检查结果。只有未进入提交时才传播整体失败。
    return current && report.ProposedBatch != 0 ? Status{} : committed;
}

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
    auto files = ForgeFiles(view);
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

Result<DeploymentView> OpenStageView(const fs::path& root, const DeploymentRequest& request, Layout layout,
                                     std::string& diagnostic)
{
    diagnostic.clear();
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
    return std::move(*view);
}

Result<StageStartup> OpenStageStartup(const fs::path& root, const DeploymentRequest& request, Layout layout,
                                      std::string_view scene, std::string& diagnostic)
{
    auto view = OpenStageView(root, request, layout, diagnostic);
    if (!view)
    {
        return std::unexpected(view.error());
    }
    auto rendererRoot = ForgeRoot(root, *view, diagnostic);
    if (!rendererRoot)
    {
        return std::unexpected(rendererRoot.error());
    }
    auto startup = ReadStageStartup(std::move(*view), scene, diagnostic);
    if (startup)
    {
        startup->AssetRoot = std::move(*rendererRoot);
    }
    return startup;
}
} // namespace pg::project
