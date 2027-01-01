#include "AssetAnalysis.h"
#include "AssetAnalysisJson.h"
#include "MappingIdentity.h"
#include "MappingJson.h"
#include "PrefabComposition.h"
#include "SceneContentIdentity.h"
#include "SceneDocumentCodec.h"
#include "SceneIssueFormat.h"
#include "SceneJson.h"
#include <AssetAnalysisTypes.h>
#include <AuthorSceneAnalysis.h>

#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetScan.h>
#include <InputMapping.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools
{
namespace detail
{
void ReportAnalysisIssue(SourceAnalysis& result, AssetIssueCategory category, std::string_view key,
                         std::string_view location, std::string_view reason)
{
    AssetIssue issue{
        .Category = category,
        .Key = std::string(key),
        .Location = std::string(location),
        .RelatedIdentity = {},
        .Reason = std::string(reason),
    };
    if (result.Id.IsValid())
    {
        issue.RelatedIdentity = result.Id;
    }
    result.Issues.push_back(std::move(issue));
}

std::optional<Json> ReadAnalysisJson(SourceAnalysis& result, std::string_view key, std::string_view bytes,
                                     std::string_view rootLocation)
{
    constexpr std::size_t kMaxDepth = 128;
    if (bytes.size() > scene::kMaxSceneSourceBytes)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidDocument, key, rootLocation, "作者文档超过大小限制");
        return std::nullopt;
    }
    auto value = scene::detail::ParseSceneJson(bytes, kMaxDepth);
    if (!value)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidDocument, key,
                            std::string(rootLocation) + value.error().Path,
                            scene::detail::IssueName(value.error().Reason));
        return std::nullopt;
    }
    return std::move(*value);
}

const Json& Member(const Json& object, std::string_view field)
{
    static const Json kMissing;
    const auto found = object.find(field);
    return found == object.end() ? kMissing : *found;
}

std::optional<std::uint64_t> UnsignedInteger(const Json& value)
{
    if (const auto* number = value.get_ptr<const Json::number_unsigned_t*>())
    {
        return *number;
    }
    if (const auto* number = value.get_ptr<const Json::number_integer_t*>(); number != nullptr && *number >= 0)
    {
        return static_cast<std::uint64_t>(*number);
    }
    return std::nullopt;
}

bool ReadSourceHeader(SourceAnalysis& result, const FileRecord& file, const Json& root, std::uint32_t version)
{
    if (!root.is_object())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidDocument, file.Key, {}, "作者文档应为 JSON 对象");
        return false;
    }
    const auto* text = Member(root, "asset").get_ptr<const std::string*>();
    if (text != nullptr)
    {
        if (const auto id = ParseAssetId(*text))
        {
            result.Id = *id;
        }
    }
    if (!result.Id.IsValid())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidIdentity, file.Key, "/asset", "无效的资产 ID");
    }
    const auto actual = UnsignedInteger(Member(root, "version"));
    if (actual && *actual <= std::numeric_limits<std::uint32_t>::max())
    {
        result.Version = static_cast<std::uint32_t>(*actual);
    }
    if (actual != version)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kUnsupportedVersion, file.Key, "/version",
                            "不支持的作者文档版本");
    }
    if (const auto tags = root.find("tags"); tags != root.end())
    {
        if (!tags->is_array())
        {
            ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, file.Key, "/tags", "标签必须为数组");
        }
        else
        {
            for (std::size_t index = 0; index < tags->size(); ++index)
            {
                const auto* tag = tags->at(index).get_ptr<const std::string*>();
                if (tag == nullptr || tag->empty() || tag->contains('\0') || tag->starts_with('.') ||
                    tag->ends_with('.') || tag->contains(".."))
                {
                    ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, file.Key,
                                        "/tags/" + std::to_string(index), "无效的层级标签");
                }
                else
                {
                    result.Tags.push_back(*tag);
                }
            }
        }
    }
    return result.Issues.empty();
}
} // namespace detail

namespace
{
using detail::Json;
using detail::Member;
using detail::ReportAnalysisIssue;

constexpr ReferencePolicyOverrides kBuiltinOverrides{
    .Load = ReferenceLoad::kSoft,
    .Location = ReferenceLocation::kExternal,
    .Scope = ReferenceScope::kEditorOnly,
};
constexpr ReferencePolicyOverrides kRenderableOverrides{
    .Load = ReferenceLoad::kHard,
    .Location = ReferenceLocation::kExternal,
    .Scope = ReferenceScope::kEditorOnly,
};
constexpr std::array kBuiltinResources{
    ResourceFieldSchema{
        .Component = scene::kSceneRenderableComponent,
        .Field = scene::kSceneMeshField,
        .ExpectedKind = AssetKind::kMesh,
        .Defaults = {.Load = ReferenceLoad::kSoft},
        .AllowedOverrides = kRenderableOverrides,
    },
    ResourceFieldSchema{
        .Component = scene::kSceneRenderableComponent,
        .Field = scene::kSceneMaterialField,
        .ExpectedKind = AssetKind::kMaterial,
        .Defaults = {.Load = ReferenceLoad::kSoft},
        .AllowedOverrides = kRenderableOverrides,
    },
};

template <typename Policy>
bool ReadPolicy(const Json& object, const char* name, std::string_view defaultName, std::string_view alternateName,
                Policy alternate, std::optional<Policy> allowed, Policy& effective, std::optional<Policy>& overridden)
{
    const auto member = object.find(name);
    if (member == object.end())
    {
        return true;
    }
    const auto* text = member->template get_ptr<const std::string*>();
    if (text == nullptr || (*text != defaultName && *text != alternateName))
    {
        return false;
    }
    const Policy parsed = *text == alternateName ? alternate : Policy{};
    if (parsed != effective && allowed != parsed)
    {
        return false;
    }
    effective = parsed;
    overridden = parsed;
    return true;
}

void ReadProductReference(SourceAnalysis& result, const Json& value, const ResourceFieldSchema& schema,
                          ReferenceSite site, bool allowShorthand = false)
{
    const auto report = [&](std::string_view part, std::string_view reason)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, site.Location + std::string(part),
                            reason);
    };
    const bool shortForm = allowShorthand && value.is_string();
    if (!shortForm && !value.is_object())
    {
        report({}, "资源字段必须为产品引用对象");
        return;
    }
    const auto* asset = (shortForm ? value : Member(value, "asset")).get_ptr<const std::string*>();
    if (asset != nullptr)
    {
        if (const auto id = ParseAssetId(*asset))
        {
            site.Target.Asset = *id;
        }
    }
    if (!site.Target.Asset.IsValid())
    {
        report(shortForm ? "" : "/asset", "无效的引用资产 ID");
        return;
    }
    site.Policy = schema.Defaults;
    if (!shortForm)
    {
        if (const auto subId = value.find("subId"); subId != value.end())
        {
            const auto number = detail::UnsignedInteger(*subId);
            if (!number || *number > std::numeric_limits<std::uint32_t>::max())
            {
                report("/subId", "SubId 超出无符号 32 位整数范围");
                return;
            }
            site.Target.SubId = static_cast<std::uint32_t>(*number);
        }
        for (const auto& [name, member] : value.items())
        {
            if (name != "asset" && name != "subId" && name != "load" && name != "location" && name != "scope")
            {
                report("/" + (Json::json_pointer{} / name).to_string().substr(1), "未知的产品引用字段");
                return;
            }
        }
        if (!ReadPolicy(value, "load", "Hard", "Soft", ReferenceLoad::kSoft, schema.AllowedOverrides.Load,
                        site.Policy.Load, site.Overrides.Load))
        {
            report("/load", "Schema 不允许此加载策略覆盖");
            return;
        }
        if (!ReadPolicy(value, "location", "Local", "External", ReferenceLocation::kExternal,
                        schema.AllowedOverrides.Location, site.Policy.Location, site.Overrides.Location))
        {
            report("/location", "Schema 不允许此交付策略覆盖");
            return;
        }
        if (!ReadPolicy(value, "scope", "Runtime", "EditorOnly", ReferenceScope::kEditorOnly,
                        schema.AllowedOverrides.Scope, site.Policy.Scope, site.Overrides.Scope))
        {
            report("/scope", "Schema 不允许此作用范围覆盖");
            return;
        }
    }
    site.ExpectedKind = schema.ExpectedKind;
    result.References.push_back(std::move(site));
}

const ResourceFieldSchema* FindResourceSchema(const AnalysisContext& context, const scene::FieldKey& field)
{
    const auto matches = [&](const ResourceFieldSchema& schema)
    { return schema.Component == field.Component && schema.Field == field.Field; };
    if (const auto found = std::ranges::find_if(context.ResourceFields, matches); found != context.ResourceFields.end())
    {
        return &*found;
    }
    const auto builtin = std::ranges::find_if(kBuiltinResources, matches);
    return builtin == kBuiltinResources.end() ? nullptr : &*builtin;
}

enum class SceneView : std::uint8_t
{
    kRegistry,
    kAuthor,
};

void AnalyzeSceneField(SourceAnalysis& result, const AnalysisContext& context, const scene::FieldSchema& schema,
                       scene::FieldValue& value, scene::FieldKey field, const std::string& path, SceneView view)
{
    const auto component = schema.find(field.Component);
    if (component == schema.end() || !component->second.contains(field.Field))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, path, "字段未在场景 Schema 中声明");
        return;
    }
    const auto& description = component->second.at(field.Field);
    auto* literal = std::get_if<std::string>(&value.Data);
    const auto location = path + (literal == nullptr ? "/reference" : "/json");
    if (value.Type != description.Type)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, path + "/type",
                            "字段类型与 Schema 不符");
        return;
    }
    if (description.Kind != scene::FieldKind::kResource)
    {
        if (const auto fieldValue = scene::detail::DecodeSceneField(field.Field, description, value); !fieldValue)
        {
            ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, location,
                                scene::detail::IssueName(fieldValue.error()));
        }
        else if (literal != nullptr && view == SceneView::kRegistry)
        {
            // 合成图仅使用本字段的类型和位置。保留经过校验的形状，不保存普通作者值。
            *literal = value.Type == scene::kSceneAffineType ? kCompositionAffine : kCompositionValue;
        }
        return;
    }
    const auto* resource = FindResourceSchema(context, field);
    if (resource == nullptr || resource->ExpectedKind == AssetKind::kUnknown || literal == nullptr)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, location,
                            "资源字段需要声明产品 Kind 和 JSON 产品引用");
        return;
    }
    if (const auto json = detail::ReadAnalysisJson(result, result.Key, *literal, location))
    {
        const auto errors = result.Issues.size();
        ReadProductReference(
            result, *json, *resource,
            {.Target = ProductId(), .Key = result.Key, .Location = location, .Field = std::move(field)});
        if (view == SceneView::kRegistry)
        {
            *literal = kCompositionResource;
        }
        else if (result.Issues.size() == errors)
        {
            *literal = Json(*literal).dump();
        }
    }
}

void AnalyzeSceneFields(SourceAnalysis& result, scene::SceneDocument& document, const AnalysisContext& context,
                        SceneView view, scene::FieldKey* firstInvalid = nullptr)
{
    const auto builtin = context.SceneSchema == nullptr ? scene::BuiltinSceneSchema() : scene::FieldSchema{};
    const auto& schema = context.SceneSchema == nullptr ? builtin : *context.SceneSchema;
    const auto analyze = [&](scene::FieldValue& value, const scene::FieldKey& field, const std::string& path)
    {
        const bool first = firstInvalid != nullptr && result.Issues.empty();
        AnalyzeSceneField(result, context, schema, value, field, path, view);
        if (first && !result.Issues.empty())
        {
            *firstInvalid = field;
        }
    };
    if (context.SceneSchemaInput != nullptr)
    {
        result.AuxiliaryInputs.push_back({.File = *context.SceneSchemaInput, .Location = {}});
    }
    for (std::size_t nodeIndex = 0; nodeIndex < document.Nodes.size(); ++nodeIndex)
    {
        auto& node = document.Nodes.at(nodeIndex);
        if (view == SceneView::kRegistry)
        {
            node.Name.clear();
        }
        for (std::size_t componentIndex = 0; componentIndex < node.Components.size(); ++componentIndex)
        {
            auto& component = node.Components.at(componentIndex);
            const auto path = "/nodes/" + std::to_string(nodeIndex) + "/components/" + std::to_string(componentIndex);
            const auto fields = schema.find(component.Id);
            if (fields == schema.end())
            {
                ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, path + "/id",
                                    "场景组件未在 Schema 中声明");
                continue;
            }
            for (const auto& [id, description] : fields->second)
            {
                if (description.MustBePresent &&
                    !std::ranges::contains(component.Fields, id, &scene::DocumentField::Id))
                {
                    ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, path + "/fields",
                                        "缺少必需字段 " + scene::detail::WriteId(id));
                }
            }
            for (std::size_t fieldIndex = 0; fieldIndex < component.Fields.size(); ++fieldIndex)
            {
                auto& field = component.Fields.at(fieldIndex);
                analyze(field.Value,
                        {.Object = {.Placements = {}, .Node = node.Id}, .Component = component.Id, .Field = field.Id},
                        path + "/fields/" + std::to_string(fieldIndex) + "/value");
            }
        }
    }
    for (std::size_t index = 0; index < document.Placements.size(); ++index)
    {
        const auto& placement = document.Placements.at(index);
        result.References.push_back({
            .Target = {.Asset = placement.Asset},
            .ExpectedKind = placement.Kind == scene::PlacementKind::kPrefab ? AssetKind::kPrefab : AssetKind::kScene,
            .TargetKind = ReferenceTargetKind::kSource,
            .Key = result.Key,
            .Location = "/placements/" + std::to_string(index) + "/asset",
            .Field =
                {
                    .Object = {.Placements = {placement.Id}, .Node = {}},
                    .Component = scene::ComponentId(),
                    .Field = scene::FieldId(),
                },
        });
    }
    for (std::size_t index = 0; index < document.Overrides.size(); ++index)
    {
        auto& overrideRecord = document.Overrides.at(index);
        auto field = overrideRecord.Key;
        field.Object.Placements.insert(field.Object.Placements.begin(), overrideRecord.TopPlacement);
        analyze(overrideRecord.OriginalValue, field, "/overrides/" + std::to_string(index) + "/original");
    }
}

void AnalyzeScene(SourceAnalysis& result, const Json& root, const AnalysisContext& context)
{
    auto document = scene::detail::DecodeSceneSource(root);
    if (!document)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, document.error().Path,
                            scene::detail::IssueName(document.error().Reason));
        return;
    }
    if ((document->Kind == scene::DocumentKind::kPrefab) != (result.Kind == AssetKind::kPrefab))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, "/kind", "文档 Kind 与扩展名不符");
        return;
    }
    AnalyzeSceneFields(result, *document, context, SceneView::kRegistry);
    document->Tags.reset();
    result.Scene = std::move(*document);
}

void AnalyzeMapping(SourceAnalysis& result, const Json& root, const AnalysisContext& context)
{
    const auto id = input::content::ParseMappingId(FormatAssetId(result.Id));
    if (!id)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidIdentity, result.Key, "/asset", "无效的输入映射 ID");
        return;
    }
    auto mapping = input::content::ReadSourceMapping(*id, root);
    if (!mapping)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, result.Key, mapping.error().FieldPath,
                            mapping.error().Reason);
        return;
    }
    if (const auto initial = std::ranges::find(context.InitialMappings, *id, &input::MappingActivation::Id);
        initial != context.InitialMappings.end())
    {
        result.InitialMappingPriority = initial->Priority;
    }
    result.Mapping = std::move(*mapping);
}

void AnalyzeNative(SourceAnalysis& result, const FileRecord& file, std::string_view bytes,
                   const AnalysisContext& context)
{
    constexpr auto kKinds = std::to_array<std::pair<std::string_view, AssetKind>>({
        {".scene", AssetKind::kScene},
        {".prefab", AssetKind::kPrefab},
        {".input", AssetKind::kInputMapping},
        {".material", AssetKind::kMaterial},
        {".importpreset", AssetKind::kImportPreset},
    });
    const auto kind = std::ranges::find_if(kKinds, [&](const auto& entry) { return file.Key.ends_with(entry.first); });
    if (kind == kKinds.end())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidDocument, file.Key, {}, "未知的原生资产扩展名");
        return;
    }
    result.Kind = kind->second;
    const auto root = detail::ReadAnalysisJson(result, file.Key, bytes);
    const auto version = result.Kind == AssetKind::kMaterial || result.Kind == AssetKind::kImportPreset ? 1U : 2U;
    if (!root || !detail::ReadSourceHeader(result, file, *root, version))
    {
        return;
    }
    switch (result.Kind)
    {
    case AssetKind::kScene:
    case AssetKind::kPrefab:
        AnalyzeScene(result, *root, context);
        break;
    case AssetKind::kInputMapping:
        AnalyzeMapping(result, *root, context);
        break;
    case AssetKind::kMaterial:
        ReadProductReference(result, Member(*root, "baseColorTexture"),
                             {
                                 .Component = scene::ComponentId(),
                                 .Field = scene::FieldId(),
                                 .ExpectedKind = AssetKind::kTexture,
                                 .AllowedOverrides = kBuiltinOverrides,
                             },
                             {.Target = ProductId(), .Key = file.Key, .Location = "/baseColorTexture"}, true);
        break;
    case AssetKind::kImportPreset:
        detail::AnalyzeImportPreset(result, file, *root, context);
        break;
    default:
        break;
    }
    if (result.Issues.empty() && result.Kind != AssetKind::kPrefab && result.Kind != AssetKind::kImportPreset)
    {
        result.Products.push_back({.Id = {.Asset = result.Id}, .Kind = result.Kind, .SourceKey = {}});
    }
}

struct ObservedAnalysisInput
{
    const FileRecord* File{};
    SourceAnalysis* Source{};
    std::string_view Location;
    std::string_view AccessKey;
};

template <typename Key, typename Difference>
void ReportInputConflicts(std::map<Key, std::vector<ObservedAnalysisInput>>& groups, AssetIssueCategory category,
                          std::string_view message, Difference differs)
{
    for (auto& [key, inputs] : groups)
    {
        const auto distinctFromFirst = [&](const ObservedAnalysisInput& input)
        { return differs(inputs.front(), input); };
        if (!std::ranges::any_of(inputs, distinctFromFirst))
        {
            continue;
        }
        std::ranges::sort(inputs, {}, [](const ObservedAnalysisInput& input)
                          { return std::tie(input.AccessKey, input.File->OriginalPath, input.File->Key); });
        const auto different = std::ranges::find_if(inputs, distinctFromFirst);
        for (const auto& input : inputs)
        {
            if (input.Source == nullptr)
            {
                continue;
            }
            const auto& other = distinctFromFirst(input) ? inputs.front() : *different;
            const auto describe = [](const ObservedAnalysisInput& observed)
            { return std::string(observed.AccessKey) + " (" + AssetPathUtf8(observed.File->OriginalPath) + ")"; };
            const auto reason = std::string(message) + " " + describe(input) + " / " + describe(other);
            const bool alreadyReported = std::ranges::any_of(input.Source->Issues,
                                                             [&](const AssetIssue& issue)
                                                             {
                                                                 return issue.Category == category &&
                                                                        issue.Key == input.Source->Key &&
                                                                        issue.Location == input.Location;
                                                             });
            if (!alreadyReported)
            {
                ReportAnalysisIssue(*input.Source, category, input.Source->Key, input.Location, reason);
            }
            input.Source->Products.clear();
        }
    }
}
} // namespace

std::span<const ResourceFieldSchema> BuiltinResourceFields() noexcept { return kBuiltinResources; }

SourceAnalysis AnalyzeSource(const FileRecord& file, const AnalysisContext& context)
{
    SourceAnalysis result{};
    result.Key = file.Key;
    if (file.Role == FileRole::kNativeSource)
    {
        const auto bytes = ReadAssetInput(file, scene::kMaxSceneSourceBytes);
        if (bytes)
        {
            AnalyzeNative(result, file, *bytes, context);
        }
        else
        {
            result.Issues.push_back(bytes.error());
        }
    }
    else if (file.Role == FileRole::kExternalSource)
    {
        detail::AnalyzeExternal(result, file, context);
    }
    else
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidDocument, file.Key, {}, "该文件不声明独立资产");
    }
    ValidateAnalysisInputs({}, std::span{&result, 1U});
    return result;
}

void ValidateAnalysisInputs(std::span<const FileRecord> files, std::span<SourceAnalysis> analyses)
{
    std::map<std::string_view, SourceAnalysis*> owners;
    std::map<std::string_view, std::vector<ObservedAnalysisInput>> byAccessKey;
    std::map<std::string_view, std::vector<ObservedAnalysisInput>> byFileKey;
    std::map<std::array<std::uint64_t, 3>, std::vector<ObservedAnalysisInput>> byIdentity;
    const auto addInput = [&](const FileRecord& file, SourceAnalysis* source, std::string_view location)
    {
        if (file.PhysicalIdentity)
        {
            const ObservedAnalysisInput input{
                .File = &file,
                .Source = source,
                .Location = location,
                .AccessKey = file.AccessKey.empty() ? file.Key : file.AccessKey,
            };
            byAccessKey[input.AccessKey].push_back(input);
            byFileKey[file.Key].push_back(input);
            byIdentity[*file.PhysicalIdentity].push_back(input);
        }
    };
    for (auto& analysis : analyses)
    {
        owners.emplace(analysis.Key, &analysis);
        for (const auto& input : analysis.AuxiliaryInputs)
        {
            addInput(input.File, &analysis, input.Location);
        }
    }
    for (const auto& file : files)
    {
        const auto owner = owners.find(file.Role == FileRole::kSidecar ? file.PairedKey : file.Key);
        addInput(file, owner == owners.end() ? nullptr : owner->second, {});
    }
    const auto differentFile = [](const ObservedAnalysisInput& left, const ObservedAnalysisInput& right)
    { return left.File->PhysicalIdentity != right.File->PhysicalIdentity; };
    ReportInputConflicts(byAccessKey, AssetIssueCategory::kPathCollision, "同一规范访问键对应不同的物理文件",
                         differentFile);
    ReportInputConflicts(byFileKey, AssetIssueCategory::kPathCollision, "同一文件记录键对应不同的物理文件",
                         differentFile);
    ReportInputConflicts(byIdentity, AssetIssueCategory::kPhysicalAlias, "同一物理文件对应不同的规范访问键",
                         [](const ObservedAnalysisInput& left, const ObservedAnalysisInput& right)
                         { return left.AccessKey != right.AccessKey; });
    ReportInputConflicts(
        byIdentity, AssetIssueCategory::kInputChanged, "同一物理文件在本轮观察到不同的内容",
        [](const ObservedAnalysisInput& left, const ObservedAnalysisInput& right)
        { return left.File->Length != right.File->Length || left.File->Digest != right.File->Digest; });
}
std::expected<SourceAnalysis, scene::ContentIssue>
AnalyzeAuthorScene(scene::SceneDocument document, std::string_view key, const AnalysisContext& context)
{
    SourceAnalysis result{};
    result.Id = document.Asset;
    result.Key = key;
    result.Kind = document.Kind == scene::DocumentKind::kPrefab ? AssetKind::kPrefab : AssetKind::kScene;
    result.Version = 2;
    scene::FieldKey field{};
    AnalyzeSceneFields(result, document, context, SceneView::kAuthor, &field);
    if (!result.Issues.empty())
    {
        scene::ContentIssue issue{};
        issue.Document = document.Asset;
        issue.SourceAsset = document.Asset;
        issue.Reason = scene::ContentIssueReason::kInvalidValue;
        issue.Path = std::move(result.Issues.front().Location);
        issue.Placements = std::move(field.Object.Placements);
        issue.Node = field.Object.Node;
        issue.Component = field.Component;
        issue.Field = field.Field;
        return std::unexpected(std::move(issue));
    }
    result.Scene = std::move(document);
    return result;
}
} // namespace pg::asset_tools
