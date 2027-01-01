#include <AssetBuildTask.h>

#include "MappingIdentity.h"
#include "MappingJson.h"
#include "PrefabComposition.h"
#include "SceneContentIdentity.h"
#include "SceneDocumentCodec.h"
#include "SceneJson.h"
#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <PortableAssetPath.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools
{
namespace
{
using Json = nlohmann::json;
constexpr std::uint64_t kMaxConversionInputBytes = 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxDocumentDepth = 128;

[[nodiscard]] std::unexpected<AssetIssue> Invalid(AssetIssueCategory category, std::string_view key,
                                                  std::string_view location, std::string_view reason)
{
    return std::unexpected(AssetIssue{
        .Category = category,
        .Key = std::string(key),
        .Location = std::string(location),
        .RelatedIdentity = {},
        .Reason = std::string(reason),
    });
}

[[nodiscard]] std::vector<std::byte> Bytes(std::string_view text)
{
    const auto bytes = std::as_bytes(std::span{text});
    return {bytes.begin(), bytes.end()};
}

[[nodiscard]] std::string_view Text(const BuildInput& input)
{
    // char 可以读取字节对象表示。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const char*>(input.Bytes.data()), input.Bytes.size()};
}

[[nodiscard]] Result<Json> ReadDocument(const BuildInput& input)
{
    auto json = scene::detail::ParseSceneJson(Text(input), kMaxDocumentDepth);
    if (!json || !json->is_object())
    {
        return Invalid(AssetIssueCategory::kInvalidDocument, input.File.Key, {}, "构建输入不是可解析的 JSON 对象");
    }
    return std::move(*json);
}

void AddJson(BuildTask& task, std::string name, const Json& json)
{
    task.KeyInputs.push_back({.Name = std::move(name), .Bytes = Bytes(json.dump())});
}

[[nodiscard]] bool EngineOwned(const CookOwner& owner)
{
    return owner.Domain == AssetDomain::kEngine || owner.Domain == AssetDomain::kEnginePlugin;
}

[[nodiscard]] std::string ProductName(ProductId id)
{
    auto name = FormatAssetId(id.Asset);
    if (id.SubId != 0)
    {
        name += "-" + std::to_string(id.SubId);
    }
    return name;
}

struct Recipe
{
    BuildTaskKind Kind;
    std::string_view Generator;
    std::string_view Directory;
    std::string_view Extension;
    std::string_view Format;
    std::string BuildSettings::* Fingerprint;
    std::uint32_t BuildSettings::* Version;
};

[[nodiscard]] std::optional<Recipe> RecipeFor(AssetKind kind, std::string_view target)
{
    switch (kind)
    {
    case AssetKind::kScene:
        return Recipe{
            .Kind = BuildTaskKind::kScene,
            .Generator = "builtin.scene",
            .Directory = "Scenes/",
            .Extension = ".scene.recipe",
            .Format = "scene-recipe",
            .Fingerprint = &BuildSettings::SceneFingerprint,
            .Version = &BuildSettings::SceneVersion,
        };
    case AssetKind::kMaterial:
        return Recipe{
            .Kind = BuildTaskKind::kMaterial,
            .Generator = "builtin.material",
            .Directory = "Materials/",
            .Extension = ".material.recipe",
            .Format = "material-recipe",
            .Fingerprint = &BuildSettings::MaterialFingerprint,
            .Version = &BuildSettings::MaterialVersion,
        };
    case AssetKind::kInputMapping:
        return Recipe{
            .Kind = BuildTaskKind::kInputMapping,
            .Generator = "builtin.input",
            .Directory = "Input/",
            .Extension = ".input.recipe",
            .Format = "input-recipe",
            .Fingerprint = &BuildSettings::InputFingerprint,
            .Version = &BuildSettings::InputVersion,
        };
    case AssetKind::kMesh:
        return Recipe{
            .Kind = BuildTaskKind::kMesh,
            .Generator = "builtin.mesh",
            .Directory = "Meshes/",
            .Extension = ".bin",
            .Format = "geometry-tf",
            .Fingerprint = &BuildSettings::MeshFingerprint,
            .Version = &BuildSettings::MeshVersion,
        };
    case AssetKind::kTexture:
        return Recipe{
            .Kind = BuildTaskKind::kTexture,
            .Generator = "builtin.texture",
            .Directory = "Textures/",
            .Extension = ".tex",
            .Format = target == "Android" || target == "iOS" ? "ktx" : "dds",
            .Fingerprint = &BuildSettings::TextureFingerprint,
            .Version = &BuildSettings::TextureVersion,
        };
    case AssetKind::kUnknown:
    case AssetKind::kPrefab:
    case AssetKind::kImportPreset:
        return {};
    }
    return {};
}

[[nodiscard]] Result<BuildInput> Capture(const FileRecord& record, std::uint64_t limit)
{
    const auto relative = record.OriginalPath.lexically_normal();
    if (relative.empty() || relative.has_root_path() ||
        !std::ranges::all_of(relative, asset::detail::IsPortableAssetComponent))
    {
        return Invalid(AssetIssueCategory::kOutsideRoot, record.Key, {}, "构建输入的暂存路径超出挂载根");
    }
    auto bytes = ReadAssetInput(record, limit);
    if (!bytes)
    {
        return std::unexpected(std::move(bytes.error()));
    }
    return BuildInput{.File = record, .Bytes = Bytes(*bytes), .RelativePath = relative};
}

[[nodiscard]] Json SceneObject(const scene::ObjectKey& object)
{
    using namespace scene::detail;
    return Json::array({WriteArray(object.Placements, WriteId<scene::PlacementIdTag>), WriteId(object.Node)});
}

[[nodiscard]] Json SceneTarget(const scene::ResolvedTarget& target)
{
    using namespace scene::detail;
    return Json::array({WriteArray(target.Instance, WriteId<scene::PlacementIdTag>), SceneObject(target.Object)});
}

[[nodiscard]] Json SceneField(const scene::FieldRecipe& field)
{
    using namespace scene::detail;
    Json value;
    if (const auto* text = std::get_if<std::string>(&field.Data))
    {
        value = *text;
    }
    else if (const auto* reference = std::get_if<scene::ReferenceRecipe>(&field.Data))
    {
        value = Json::array({
            reference->Required,
            WriteOptional(reference->Target, SceneTarget),
            reference->ExternalBinding,
            WriteOptional(reference->TargetComponent, WriteId<scene::ComponentIdTag>),
        });
    }
    else
    {
        value = std::get<scene::ResourceKey>(field.Data).Value;
    }
    return Json::array({WriteId(field.Id), WriteId(field.Type), field.Data.index(), std::move(value)});
}

[[nodiscard]] Json SceneNode(const scene::NodeRecipe& node)
{
    using namespace scene::detail;
    const auto components =
        WriteArray(node.Components, [](const scene::ComponentRecipe& component)
                   { return Json::array({WriteId(component.Id), WriteArray(component.Fields, SceneField)}); });
    return Json::array({
        SceneObject(node.Key),
        WriteId(node.SourceAsset),
        node.Name,
        WriteOptional(node.Parent, SceneObject),
        components,
    });
}

[[nodiscard]] Json SceneInstance(const scene::InstanceRecipe& instance)
{
    using namespace scene::detail;
    return Json::array({
        WriteArray(instance.Placement, WriteId<scene::PlacementIdTag>),
        WriteId(instance.Asset),
        WriteOptional(instance.Anchor, SceneTarget),
        WriteArray(instance.Nodes, SceneNode),
    });
}

[[nodiscard]] Json SceneDependency(const scene::StartupDependency& dependency)
{
    using namespace scene::detail;
    Json cause;
    if (const auto* field = std::get_if<scene::FieldKey>(&dependency.Cause))
    {
        cause = Json::array({SceneObject(field->Object), WriteId(field->Component), WriteId(field->Field)});
    }
    return Json::array({
        WriteArray(dependency.Instance, WriteId<scene::PlacementIdTag>),
        std::move(cause),
        SceneTarget(dependency.Target),
    });
}

class SceneInputs final : public scene::ContentSource
{
public:
    std::map<AssetId, scene::SceneDocument> Documents;
    std::vector<ReferenceSite> Sites;

    [[nodiscard]] std::expected<scene::SceneDocument, scene::ContentIssue> Read(AssetId asset) override
    {
        const auto found = Documents.find(asset);
        if (found == Documents.end())
        {
            scene::ContentIssue issue{};
            issue.Reason = scene::ContentIssueReason::kMissingAsset;
            issue.SourceAsset = asset;
            return std::unexpected(std::move(issue));
        }
        return found->second;
    }
};

template <class Bind>
[[nodiscard]] Result<void> BindResources(scene::SceneRecipe& recipe, std::span<const ReferenceSite> sites, bool cooking,
                                         Bind bind)
{
    for (auto& instance : recipe.Instances)
    {
        for (auto& node : instance.Nodes)
        {
            for (auto& component : node.Components)
            {
                std::vector<scene::FieldRecipe> fields;
                fields.reserve(component.Fields.size());
                for (auto& field : component.Fields)
                {
                    auto* key = std::get_if<scene::ResourceKey>(&field.Data);
                    if (key == nullptr)
                    {
                        fields.push_back(std::move(field));
                        continue;
                    }
                    std::size_t position{};
                    const auto* end = std::to_address(key->Value.end());
                    const auto parsed = std::from_chars(key->Value.data(), end, position);
                    if (parsed.ec != std::errc{} || parsed.ptr != end || position >= sites.size())
                    {
                        return Invalid(AssetIssueCategory::kUnresolvedReference, {}, {},
                                       "合成后的资源位置缺少作者引用");
                    }
                    const auto& site = sites.subspan(position).front();
                    if (cooking && site.Policy.Scope == ReferenceScope::kEditorOnly)
                    {
                        continue;
                    }
                    if (auto bound = bind(*key, site, instance, node); !bound)
                    {
                        return bound;
                    }
                    fields.push_back(std::move(field));
                }
                component.Fields = std::move(fields);
            }
        }
    }
    return {};
}

[[nodiscard]] Result<void> BindSceneResources(BuildScene& scene, const SceneInputs& source, const BuildTask& task)
{
    std::map<GraphLocation, const PlannedReference*> references;
    for (const auto& reference : task.Outputs.front().References)
    {
        if (!references.emplace(reference.Edge.Location, &reference).second)
        {
            return Invalid(AssetIssueCategory::kDuplicateIdentity, reference.Edge.Location.Key,
                           reference.Edge.Location.Pointer, "同一合成位置存在多个资源引用");
        }
    }
    const auto bound =
        BindResources(scene.Recipe, source.Sites, true,
                      [&](scene::ResourceKey& key, const ReferenceSite& site, const scene::InstanceRecipe& instance,
                          const scene::NodeRecipe& node) -> Result<void>
                      {
                          GraphLocation location{
                              .Key = site.Key,
                              .Pointer = site.Location,
                              .Field = site.Field,
                          };
                          location.Field.Object.Placements = instance.Placement;
                          location.Field.Object.Placements.append_range(node.Key.Placements);
                          const auto resolved = references.find(location);
                          if (resolved == references.end() || resolved->second->Edge.To != GraphNode{site.Target})
                          {
                              return Invalid(AssetIssueCategory::kUnresolvedReference, location.Key, location.Pointer,
                                             "合成后的资源位置与本次有效依赖不一致");
                          }
                          key.Value = std::to_string(scene.Resources.size());
                          scene.Resources.push_back({.Key = key.Value, .Reference = *resolved->second});
                          references.erase(resolved);
                          return {};
                      });
    if (!bound)
    {
        return bound;
    }
    if (!references.empty())
    {
        return Invalid(AssetIssueCategory::kUnresolvedReference, task.SourceKey, {}, "有依赖缺少合成后的资源位置");
    }
    return {};
}

[[nodiscard]] Result<void> AddSceneInputs(BuildTask& task)
{
    const auto scene = ComposeBuildScene(task);
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
    if (!scene->CanonicalSchema.empty())
    {
        task.KeyInputs.push_back({.Name = "schema", .Bytes = Bytes(scene->CanonicalSchema)});
    }
    // 键投影保留实际合成值，产品编码仅在缓存未命中时执行。
    AddJson(task, "scene-instances", scene::detail::WriteArray(scene->Recipe.Instances, SceneInstance));
    AddJson(task, "scene-dependencies", scene::detail::WriteArray(scene->Recipe.Dependencies, SceneDependency));
    AddJson(task, "scene-resources",
            scene::detail::WriteArray(scene->Resources,
                                      [](const BuildSceneResource& resource)
                                      {
                                          const auto& reference = resource.Reference;
                                          const auto& id = std::get<ProductId>(reference.Edge.To);
                                          const auto& policy = reference.Edge.Policy;
                                          return Json::array({
                                              resource.Key,
                                              FormatAssetId(id.Asset),
                                              id.SubId,
                                              reference.Kind,
                                              policy.Load,
                                              policy.Location,
                                              policy.Scope,
                                          });
                                      }));
    return {};
}

[[nodiscard]] Result<void> AddMappingInput(BuildTask& task, const BuildInput& source, AssetId asset)
{
    auto document = ReadDocument(source);
    if (!document)
    {
        return std::unexpected(std::move(document.error()));
    }
    const auto id = input::content::ParseMappingId(FormatAssetId(asset));
    if (!id)
    {
        return Invalid(AssetIssueCategory::kInvalidIdentity, source.File.Key, "/asset", "无法绑定映射身份");
    }
    const auto mapping = input::content::ReadSourceMapping(*id, *document);
    if (!mapping)
    {
        return Invalid(AssetIssueCategory::kInvalidDocument, source.File.Key, mapping.error().FieldPath,
                       mapping.error().Reason);
    }
    auto bindings = Json::array();
    for (const auto& binding : mapping->Bindings)
    {
        bindings.push_back(input::content::WriteBinding(binding));
    }
    AddJson(task, "mapping", Json{{"id", FormatAssetId(asset)}, {"block", mapping->Block}, {"bindings", bindings}});
    return {};
}

[[nodiscard]] Result<void> AddMeshInputs(BuildTask& task, const SourceAnalysis& analysis, const BuildInput& source)
{
    auto document = ReadDocument(source);
    if (!document)
    {
        return std::unexpected(std::move(document.error()));
    }
    const auto buffers = document->find("buffers");
    if (buffers != document->end())
    {
        for (std::size_t index{}; index < buffers->size(); ++index)
        {
            const auto slot = "buffers/" + std::to_string(index);
            auto& buffer = buffers->at(index);
            const auto observed =
                std::ranges::find(analysis.AuxiliaryInputs, "/" + slot + "/uri", &AuxiliaryInput::Location);
            if (observed == analysis.AuxiliaryInputs.end())
            {
                continue;
            }
            const auto input = std::ranges::find(task.Inputs, observed->File, &BuildInput::File);
            const auto length = buffer.find("byteLength");
            if (input == task.Inputs.end() || length == buffer.end() || !length->is_number_unsigned() ||
                length->get<std::uint64_t>() > input->Bytes.size())
            {
                return Invalid(AssetIssueCategory::kInputChanged, source.File.Key, "/" + slot,
                               "外部缓冲不能按声明重读");
            }
            const auto bytes = std::span{input->Bytes}.first(length->get<std::size_t>());
            task.KeyInputs.push_back({.Name = slot, .Bytes = {bytes.begin(), bytes.end()}});
            // Forge 按槽消费已读取的缓冲，URI 只负责定位原文件。
            buffer.at("uri") = slot;
        }
    }
    AddJson(task, "gltf", *document);
    return {};
}

[[nodiscard]] Result<void> FillInputs(BuildTask& task, const SourceAnalysis& analysis, const BuildSettings& settings)
{
    const auto source = std::ranges::find(task.Inputs, task.SourceKey,
                                          [](const BuildInput& value) -> const auto& { return value.File.Key; });
    if (source == task.Inputs.end())
    {
        return Invalid(AssetIssueCategory::kUnreadable, task.SourceKey, {}, "缺少生成器源文件");
    }
    switch (task.Kind)
    {
    case BuildTaskKind::kScene:
        return AddSceneInputs(task);
    case BuildTaskKind::kMaterial:
    {
        auto document = ReadDocument(*source);
        if (!document)
        {
            return std::unexpected(std::move(document.error()));
        }
        document->erase("tags");
        AddJson(task, "material", *document);
        break;
    }
    case BuildTaskKind::kInputMapping:
        return AddMappingInput(task, *source, analysis.Id);
    case BuildTaskKind::kMesh:
        task.MeshSettings = settings.MeshSettings;
        return AddMeshInputs(task, analysis, *source);
    case BuildTaskKind::kTexture:
    {
        const auto& size = analysis.EffectiveSettings.MaxSize;
        task.TextureMaxSize = size ? size->Value : settings.DefaultTextureMaxSize;
        if (task.TextureMaxSize == 0 || task.TextureMaxSize > settings.DeviceMaxTextureSize)
        {
            return Invalid(AssetIssueCategory::kInvalidSettings, size ? size->Key : task.SourceKey,
                           size ? size->Location : "/maxSize", "纹理尺寸超出目标设备限制");
        }
        if (size && size->Layer == SettingLayer::kProject)
        {
            task.SharedEngine = task.SharedEngine && task.TextureMaxSize == settings.PublicTextureMaxSize;
        }
        if (!size && settings.DefaultTextureMaxSize != settings.PublicTextureMaxSize)
        {
            task.SharedEngine = false;
        }
        task.KeyInputs.push_back({.Name = "png", .Bytes = source->Bytes});
        break;
    }
    case BuildTaskKind::kInputIndex:
        return Invalid(AssetIssueCategory::kInvalidField, task.SourceKey, {}, "输入索引需要已生成的映射成员");
    }
    return {};
}

[[nodiscard]] Result<void> AddProduct(BuildTask& task, const PlannedProduct& product, const Recipe& recipe,
                                      const ProductDeclaration& declaration)
{
    const auto slot = product.Id.SubId == 0 ? std::string("main") : "part/" + declaration.SourceKey;
    const auto match = std::ranges::find(product.Inputs, task.SourceKey, &FileRecord::Key);
    if (match == product.Inputs.end())
    {
        return Invalid(AssetIssueCategory::kUnreadable, task.SourceKey, {}, "缺少产品的来源文件记录");
    }
    task.Outputs.push_back({
        .Name = slot,
        .Format = std::string(recipe.Format),
        .Version = 1,
        .Id = product.Id,
        .Kind = product.Kind,
        .Member = BuildProductMember(product.Kind, product.Id, *match),
        .Purpose = "main",
        .References = product.References,
    });
    for (const auto& input : product.Inputs)
    {
        if (std::ranges::contains(task.Inputs, input, &BuildInput::File))
        {
            continue;
        }
        const auto limit =
            input.Key.ends_with(".png") || (task.Kind == BuildTaskKind::kMesh && input.Role == FileRole::kAuxiliary)
                ? kMaxConversionInputBytes
                : scene::kMaxSceneSourceBytes;
        auto captured = Capture(input, limit);
        if (!captured)
        {
            return std::unexpected(std::move(captured.error()));
        }
        task.Inputs.push_back(std::move(*captured));
    }
    return {};
}
} // namespace

void MarkSceneResources(scene::SceneDocument& document, const SourceAnalysis& analysis,
                        std::vector<ReferenceSite>& sites)
{
    std::map<scene::FieldKey, const ReferenceSite*> fields;
    for (const auto& site : analysis.References)
    {
        if (site.TargetKind == ReferenceTargetKind::kProduct)
        {
            fields.emplace(site.Field, &site);
        }
    }
    const auto mark = [&](scene::FieldValue& value, const scene::FieldKey& field)
    {
        const auto site = fields.find(field);
        if (site != fields.end())
        {
            const auto token = std::to_string(sites.size());
            sites.push_back(*site->second);
            value.Data = '"' + token + '"';
        }
    };
    for (auto& node : document.Nodes)
    {
        for (auto& component : node.Components)
        {
            for (auto& field : component.Fields)
            {
                mark(field.Value,
                     {.Object = {.Placements = {}, .Node = node.Id}, .Component = component.Id, .Field = field.Id});
            }
        }
    }
    for (auto& overrideRecord : document.Overrides)
    {
        auto key = overrideRecord.Key;
        key.Object.Placements.insert(key.Object.Placements.begin(), overrideRecord.TopPlacement);
        mark(overrideRecord.OriginalValue, key);
    }
}

Result<void> ProjectSceneResources(scene::Composition& composition, const RegistrySnapshot& snapshot,
                                   std::span<const ReferenceSite> sites)
{
    return BindResources(
        composition.Recipe, sites, false,
        [&](scene::ResourceKey& key, const ReferenceSite& site, const scene::InstanceRecipe&,
            const scene::NodeRecipe&) -> Result<void>
        {
            // 快照确定文档来源，目标允许暂缺，不能用磁盘分析覆盖内存中的新引用。
            if (!snapshot.FindSourceAt(site.Key) || site.TargetKind != ReferenceTargetKind::kProduct ||
                !site.Target.Asset.IsValid())
            {
                return Invalid(AssetIssueCategory::kUnresolvedReference, site.Key, site.Location,
                               "作者引用的来源或目标无效");
            }
            auto& product = key.Product.emplace();
            const auto id = site.Target.Asset;
            for (std::size_t i = 0; i < 8; ++i)
            {
                const auto shift = (7 - i) * 8;
                product.Asset.at(i) = static_cast<std::byte>(id.High >> shift);
                product.Asset.at(i + 8) = static_cast<std::byte>(id.Low >> shift);
            }
            product.SubId = site.Target.SubId;
            switch (site.ExpectedKind)
            {
            case AssetKind::kMesh:
                product.Kind = "Mesh";
                break;
            case AssetKind::kMaterial:
                product.Kind = "Material";
                break;
            case AssetKind::kTexture:
                product.Kind = "Texture";
                break;
            default:
                return Invalid(AssetIssueCategory::kReferenceKindMismatch, site.Key, site.Location, "不支持的资源类型");
            }
            product.Load =
                site.Policy.Load == ReferenceLoad::kHard ? scene::ResourceLoad::kHard : scene::ResourceLoad::kSoft;
            product.Location = site.Policy.Location == ReferenceLocation::kExternal ? scene::ResourceLocation::kExternal
                                                                                    : scene::ResourceLocation::kLocal;
            key.Value.clear();
            return {};
        });
}

Result<BuildScene> ComposeBuildScene(const BuildTask& task)
{
    const auto* registry = task.Registry();
    if (task.Kind != BuildTaskKind::kScene || registry == nullptr || task.Outputs.size() != 1U)
    {
        return Invalid(AssetIssueCategory::kInvalidDocument, task.SourceKey, {}, "缺少唯一的场景输出或快照");
    }
    SceneInputs source;
    BuildScene result{};
    std::optional<scene::FieldSchema> schema;
    for (const auto& input : task.Inputs)
    {
        const auto json = ReadDocument(input);
        if (!json)
        {
            return std::unexpected(json.error());
        }
        const auto* author = registry->FindSourceAt(input.File.Key);
        if (author != nullptr && author->Analysis.Scene)
        {
            auto document = scene::detail::DecodeSceneSource(*json);
            if (!document || document->Asset != author->Analysis.Id)
            {
                return Invalid(AssetIssueCategory::kInvalidDocument, input.File.Key,
                               document ? "/asset" : document.error().Path, "构建快照中的场景文档与来源不一致");
            }
            MarkSceneResources(*document, author->Analysis, source.Sites);
            const auto asset = document->Asset;
            if (!source.Documents.emplace(asset, std::move(*document)).second)
            {
                return Invalid(AssetIssueCategory::kDuplicateIdentity, input.File.Key, "/asset",
                               "场景任务存在重复文档身份");
            }
            continue;
        }
        auto decoded = scene::detail::DecodeSceneSchema(Text(input));
        if (!decoded || schema)
        {
            return Invalid(AssetIssueCategory::kInvalidDocument, input.File.Key, {}, "场景任务需要唯一且有效的 Schema");
        }
        schema.emplace(std::move(*decoded));
        result.CanonicalSchema = json->dump();
    }
    if (!schema)
    {
        schema.emplace(scene::BuiltinSceneSchema());
    }
    auto composed = scene::detail::ComposePrefab(task.Outputs.front().Id.Asset, source, *schema);
    if (!composed.Issues.empty())
    {
        return Invalid(AssetIssueCategory::kInvalidDocument, task.SourceKey, composed.Issues.front().Path,
                       "无法合成构建快照中的场景");
    }
    result.Recipe = std::move(composed.Recipe);
    if (auto bound = BindSceneResources(result, source, task); !bound)
    {
        return std::unexpected(std::move(bound.error()));
    }
    return result;
}

std::string BuildProductMember(AssetKind kind, ProductId id, const FileRecord& source)
{
    const auto recipe = RecipeFor(kind, {});
    if (!recipe)
    {
        return {};
    }
    if (kind == AssetKind::kMesh || kind == AssetKind::kTexture)
    {
        auto relative = source.OriginalPath.lexically_normal();
        if (id.SubId != 0)
        {
            relative.replace_extension();
            relative += "-" + std::to_string(id.SubId);
            relative += recipe->Extension;
        }
        else
        {
            relative.replace_extension(recipe->Extension);
        }
        return std::string(recipe->Directory) + AssetPathUtf8(relative);
    }
    return std::string(recipe->Directory) + ProductName(id) + std::string(recipe->Extension);
}

Result<std::vector<BuildTask>> PlanTasks(const CookPlan& plan, const BuildSettings& settings)
{
    if (!plan.Snapshot || !plan.Snapshot->ReferencesChecked() || settings.Target.empty())
    {
        return Invalid(AssetIssueCategory::kInputChanged, {}, {}, "构建任务需要已判权的快照和明确的目标");
    }
    if (plan.Snapshot->AnalysisTarget() != settings.Target)
    {
        return Invalid(AssetIssueCategory::kInvalidSettings, {}, "/target", "构建目标与 Registry 分析目标不一致");
    }
    std::map<std::string, std::size_t, std::less<>> groups;
    std::map<ProductId, CookOwner> owners;
    for (const auto& product : plan.Products)
    {
        if (!owners.emplace(product.Id, product.Owner).second)
        {
            return Invalid(AssetIssueCategory::kDuplicateIdentity, {}, ProductName(product.Id), "产品存在多个生产者");
        }
        if (!plan.Snapshot->MatchesCookReferences(product.Id, product.References))
        {
            return Invalid(AssetIssueCategory::kForbiddenReference, {}, ProductName(product.Id),
                           "构建计划的依赖与授权声明不一致");
        }
    }
    std::vector<BuildTask> tasks;
    for (const auto& product : plan.Products)
    {
        const auto declarations = plan.Snapshot->FindProduct(product.Id);
        if (declarations.size() != 1U || declarations.front().Source != product.Source ||
            declarations.front().Declaration->Kind != product.Kind)
        {
            return Invalid(AssetIssueCategory::kUnresolvedReference, {}, ProductName(product.Id),
                           "产品声明与当前快照不一致");
        }
        const auto& analysis = product.Source->Analysis;
        const auto recipe = RecipeFor(product.Kind, settings.Target);
        if (!recipe || settings.*recipe->Version == 0)
        {
            return Invalid(AssetIssueCategory::kUnsupportedVersion, analysis.Key, {}, "产品缺少有效的内建生成器");
        }
        const auto groupKey = analysis.Key + "/" + std::string(recipe->Generator);
        const auto [group, inserted] = groups.try_emplace(groupKey, tasks.size());
        if (inserted)
        {
            auto& task = tasks.emplace_back();
            task.Kind = recipe->Kind;
            task.Owner = product.Owner;
            task.SharedEngine = EngineOwned(product.Owner);
            task.SourceKey = analysis.Key;
            task.Generator = recipe->Generator;
            task.AlgorithmVersion = settings.*recipe->Version;
            task.Fingerprint = settings.*recipe->Fingerprint;
            task.Target = settings.Target;
            task.Snapshot = plan.Snapshot;
        }
        auto& task = tasks.at(group->second);
        if (task.Owner != product.Owner)
        {
            return Invalid(AssetIssueCategory::kInvalidDomain, analysis.Key, {}, "同一生成器的产品归属不一致");
        }
        if (auto added = AddProduct(task, product, *recipe, *declarations.front().Declaration); !added)
        {
            return std::unexpected(std::move(added.error()));
        }
        const auto& size = analysis.EffectiveSettings.MaxSize;
        const bool privateInput =
            std::ranges::contains(product.ProjectInputs, analysis.Key) ||
            (task.Kind != BuildTaskKind::kTexture && !product.ProjectInputs.empty()) ||
            (size && (size->Layer == SettingLayer::kPreset || size->Layer == SettingLayer::kPresetTarget) &&
             analysis.Preset && std::ranges::contains(product.ProjectInputs, analysis.Preset->File.Key));
        task.SharedEngine = task.SharedEngine && !privateInput;
        for (const auto& reference : product.References)
        {
            const auto* target = std::get_if<ProductId>(&reference.Edge.To);
            const auto owner = target == nullptr ? owners.end() : owners.find(*target);
            if (owner != owners.end() && !EngineOwned(owner->second))
            {
                task.SharedEngine = false;
            }
        }
    }
    std::map<CookOwner, std::set<std::u32string>> members;
    for (auto& task : tasks)
    {
        std::ranges::sort(task.Outputs, {}, &BuildOutput::Name);
        const auto* source = plan.Snapshot->FindSourceAt(task.SourceKey);
        if (source == nullptr)
        {
            return Invalid(AssetIssueCategory::kUnresolvedReference, task.SourceKey, {}, "快照缺少生成器来源");
        }
        if (auto inputs = FillInputs(task, source->Analysis, settings); !inputs)
        {
            return std::unexpected(std::move(inputs.error()));
        }
        auto& ownerMembers = members[task.Owner];
        for (const auto& output : task.Outputs)
        {
            const std::filesystem::path member{std::u8string(output.Member.begin(), output.Member.end())};
            if (!HasPortableAssetPath(member) || !ownerMembers.insert(FoldAssetPath(member)).second)
            {
                return Invalid(AssetIssueCategory::kPathCollision, task.SourceKey, output.Member,
                               "同一交付单元内的产品路径不合法或存在别名");
            }
        }
    }
    return tasks;
}

} // namespace pg::asset_tools
