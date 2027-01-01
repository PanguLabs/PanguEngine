#include "SceneDocumentCodec.h"

#include "SceneContentIdentity.h"
#include "SceneJson.h"

#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <array>
#include <cstddef>
#include <expected>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::scene::detail
{
namespace
{
constexpr unsigned kAuthorVersion = 2;
constexpr unsigned kSchemaVersion = 1;
constexpr std::size_t kMaxSchemaDepth = 16;
constexpr std::size_t kMaxSchemaValues = std::size_t{64} * 1024;

struct SchemaField
{
    FieldId Id;
    FieldDescription Description;
};

struct SchemaComponent
{
    ComponentId Id;
    std::vector<SchemaField> Fields;
};

bool ReadSchemaField(const Reader& at, SchemaField& field)
{
    constexpr std::array<std::string_view, 4> kKinds{"value", "nullableReference", "requiredReference", "resource"};
    auto& description = field.Description;
    if (!at.RequireObject() || !at.At("id").ReadId(field.Id) || !at.At("type").ReadId(description.Type) ||
        !at.At("kind").ReadKind(description.Kind, kKinds) ||
        !at.At("targetComponent").ReadOptionalId(description.TargetComponent) ||
        !at.At("mustBePresent").ReadBool(description.MustBePresent))
    {
        return false;
    }
    const auto hasTarget =
        description.Kind == FieldKind::kNullableReference || description.Kind == FieldKind::kRequiredReference;
    return (!description.TargetComponent || hasTarget) ||
           at.At("targetComponent").Fail(ContentIssueReason::kInvalidValue);
}

constexpr std::array<std::string_view, 2> kDocumentKinds{"scene", "prefab"};
constexpr std::array<std::string_view, 2> kPlacementKinds{"prefab", "scene"};
constexpr std::array<std::string_view, 3> kReferenceKinds{"nullable", "required", "external"};

template <typename Enum, std::size_t Count>
std::string_view WriteKind(Enum kind, const std::array<std::string_view, Count>& names)
{
    const auto index = static_cast<std::size_t>(kind);
    return index < names.size() ? names.at(index) : std::string_view{};
}

bool ReadObjectPath(const Reader& reader, ObjectKey& key)
{
    return reader.RequireObject() && reader.At("placements").ReadIds(key.Placements);
}

Json WriteObject(const ObjectKey& key)
{
    return {{"placements", WriteArray(key.Placements, WriteId<PlacementIdTag>)}, {"node", WriteId(key.Node)}};
}

bool ReadTarget(Reader reader, ReferenceTarget& target)
{
    if (!reader.RequireObject() || !reader.At("top").ReadOptionalId(target.TopPlacement))
    {
        return false;
    }
    reader.Context().Target = target;
    auto object = reader.At("object");
    if (!ReadObjectPath(object, target.Object))
    {
        return false;
    }
    object.Context().Target = target;
    return object.At("node").ReadId(target.Object.Node);
}

Json WriteTarget(const ReferenceTarget& target)
{
    return {
        {"top", WriteOptional(target.TopPlacement, WriteId<PlacementIdTag>)},
        {"object", WriteObject(target.Object)},
    };
}

bool ReadReference(Reader reader, ReferenceValue& value)
{
    if (!reader.RequireObject() || !reader.At("kind").ReadKind(value.Kind, kReferenceKinds) ||
        !reader.At("target").ReadOptional(value.Target, ReadTarget))
    {
        return false;
    }
    reader.Context().Target = value.Target;
    if (!reader.At("binding").ReadUtf8(value.ExternalBinding))
    {
        return false;
    }
    if (value.Kind == ReferenceKind::kExternal && value.Target)
    {
        return reader.At("target").Fail(ContentIssueReason::kInvalidValue);
    }
    if (value.Kind != ReferenceKind::kExternal && !value.ExternalBinding.empty())
    {
        return reader.At("binding").Fail(ContentIssueReason::kInvalidValue);
    }
    return true;
}

Json WriteReference(const ReferenceValue& value)
{
    return {
        {"kind", WriteKind(value.Kind, kReferenceKinds)},
        {"target", WriteOptional(value.Target, WriteTarget)},
        {"binding", value.ExternalBinding},
    };
}

bool ReadValue(const Reader& reader, FieldValue& value)
{
    if (!reader.RequireObject() || !reader.At("type").ReadId(value.Type))
    {
        return false;
    }
    const auto json = reader.At("json");
    const auto reference = reader.At("reference");
    if (json.IsNull())
    {
        return ReadReference(reference, value.Data.emplace<ReferenceValue>());
    }

    auto& payload = value.Data.emplace<std::string>();
    if (!json.ReadString(payload))
    {
        return false;
    }
    if (!reference.IsNull())
    {
        return reference.Fail(ContentIssueReason::kInvalidValue);
    }
    return (!payload.contains('\0') && Json::accept(payload)) || json.Fail(ContentIssueReason::kInvalidValue);
}

Json WriteValue(const FieldValue& value)
{
    Json json;
    Json reference;
    if (const auto* typed = std::get_if<ReferenceValue>(&value.Data))
    {
        reference = WriteReference(*typed);
    }
    else
    {
        json = std::get<std::string>(value.Data);
    }
    return {{"type", WriteId(value.Type)}, {"json", std::move(json)}, {"reference", std::move(reference)}};
}

template <typename Item, typename Id, typename Read>
bool ReadDeclarations(const Reader& reader, std::vector<Item>& values, Id ContentIssue::* location, Read read)
{
    std::set<Id> declarations;
    return reader.ReadArray(values,
                            [&](Reader entry, Item& item)
                            {
                                if (!entry.RequireObject() || !entry.At("id").ReadId(item.Id))
                                {
                                    return false;
                                }
                                entry.Context().*location = item.Id;
                                if (!declarations.insert(item.Id).second)
                                {
                                    return entry.At("id").Fail(ContentIssueReason::kDuplicateIdentity);
                                }
                                return read(entry, item);
                            });
}

bool ReadField(const Reader& reader, DocumentField& field) { return ReadValue(reader.At("value"), field.Value); }

Json WriteField(const DocumentField& field) { return {{"id", WriteId(field.Id)}, {"value", WriteValue(field.Value)}}; }

bool ReadComponent(const Reader& reader, DocumentComponent& component)
{
    return ReadDeclarations(reader.At("fields"), component.Fields, &ContentIssue::Field, ReadField);
}

Json WriteComponent(const DocumentComponent& component)
{
    return {{"id", WriteId(component.Id)}, {"fields", WriteArray(component.Fields, WriteField)}};
}

bool ReadNode(const Reader& reader, DocumentNode& node)
{
    return reader.At("name").ReadUtf8(node.Name) && reader.At("parent").ReadOptionalId(node.Parent) &&
           ReadDeclarations(reader.At("components"), node.Components, &ContentIssue::Component, ReadComponent);
}

Json WriteNode(const DocumentNode& node)
{
    return {
        {"id", WriteId(node.Id)},
        {"name", node.Name},
        {"parent", WriteOptional(node.Parent, WriteId<NodeIdTag>)},
        {"components", WriteArray(node.Components, WriteComponent)},
    };
}

bool ReadPlacement(Reader reader, DocumentPlacement& placement, std::map<PlacementId, AssetId>& assets)
{
    if (!reader.RequireObject() || !reader.At("id").ReadId(placement.Id))
    {
        return false;
    }
    reader.Context().Placements = {placement.Id};
    if (!reader.At("asset").ReadId(placement.Asset))
    {
        return false;
    }
    reader.Context().SourceAsset = placement.Asset;
    if (!assets.try_emplace(placement.Id, placement.Asset).second)
    {
        return reader.At("id").Fail(ContentIssueReason::kDuplicateIdentity);
    }
    return reader.At("kind").ReadKind(placement.Kind, kPlacementKinds) &&
           reader.At("parent").ReadOptionalId(placement.Parent);
}

Json WritePlacement(const DocumentPlacement& placement)
{
    return {
        {"id", WriteId(placement.Id)},
        {"asset", WriteId(placement.Asset)},
        {"kind", WriteKind(placement.Kind, kPlacementKinds)},
        {"parent", WriteOptional(placement.Parent, WriteId<NodeIdTag>)},
    };
}

bool ReadOverride(Reader reader, OverrideRecord& record, const std::map<PlacementId, AssetId>& assets)
{
    if (!reader.RequireObject() || !reader.At("top").ReadId(record.TopPlacement))
    {
        return false;
    }
    auto& location = reader.Context();
    location.Placements.push_back(record.TopPlacement);
    const auto asset = assets.find(record.TopPlacement);
    location.SourceAsset = asset == assets.end() ? AssetId{} : asset->second;
    if (!ReadObjectPath(reader.At("object"), record.Key.Object))
    {
        return false;
    }
    location.Placements.insert(location.Placements.end(), record.Key.Object.Placements.begin(),
                               record.Key.Object.Placements.end());
    if (!reader.At("object").At("node").ReadId(record.Key.Object.Node))
    {
        return false;
    }
    location.Node = record.Key.Object.Node;
    if (!reader.At("component").ReadId(record.Key.Component))
    {
        return false;
    }
    location.Component = record.Key.Component;
    if (!reader.At("field").ReadId(record.Key.Field))
    {
        return false;
    }
    location.Field = record.Key.Field;
    return ReadValue(reader.At("original"), record.OriginalValue);
}

Json WriteOverride(const OverrideRecord& record)
{
    return {
        {"top", WriteId(record.TopPlacement)},          {"object", WriteObject(record.Key.Object)},
        {"component", WriteId(record.Key.Component)},   {"field", WriteId(record.Key.Field)},
        {"original", WriteValue(record.OriginalValue)},
    };
}

// 使用实际编码形状检查所有对象层级，禁止重写时静默丢弃未来版本的额外成员。
// NOLINTNEXTLINE(misc-no-recursion) 仅遍历已解码的文档结构，嵌套层数受固定 Schema 约束。
[[nodiscard]] std::optional<std::string> UnknownField(const Json& input, const Json& encoded,
                                                      const Json::json_pointer& path)
{
    if (input.is_object())
    {
        for (const auto& [name, value] : input.items())
        {
            const auto member = encoded.find(name);
            if (member == encoded.end())
            {
                return (path / name).to_string();
            }
            if (auto extra = UnknownField(value, *member, path / name))
            {
                return extra;
            }
        }
    }
    else if (input.is_array())
    {
        for (std::size_t i = 0; i < input.size(); ++i)
        {
            if (auto extra = UnknownField(input.at(i), encoded.at(i), path / i))
            {
                return extra;
            }
        }
    }
    return {};
}

[[nodiscard]] Json WriteAuthorDocument(const SceneDocument& document)
{
    auto output = EncodeSceneDocumentValue(document);
    if (document.Tags)
    {
        output.emplace("tags", *document.Tags);
    }
    return output;
}

std::expected<SceneDocument, ContentIssue> DecodeJson(const Json& input)
{
    ContentIssue failure{};
    Reader root(&input, failure);
    SceneDocument document{};
    if (!root.RequireObject() || !root.At("asset").ReadId(document.Asset))
    {
        return std::unexpected(std::move(failure));
    }
    root.Context().Document = document.Asset;
    root.Context().SourceAsset = document.Asset;

    std::map<PlacementId, AssetId> assets;
    if (!root.At("version").ReadVersion(kAuthorVersion) || !root.At("kind").ReadKind(document.Kind, kDocumentKinds) ||
        !ReadDeclarations(root.At("nodes"), document.Nodes, &ContentIssue::Node, ReadNode) ||
        !root.At("placements")
             .ReadArray(document.Placements, [&](Reader entry, DocumentPlacement& placement)
                        { return ReadPlacement(std::move(entry), placement, assets); }) ||
        !root.At("overrides")
             .ReadArray(document.Overrides, [&](Reader entry, OverrideRecord& record)
                        { return ReadOverride(std::move(entry), record, assets); }))
    {
        return std::unexpected(std::move(failure));
    }
    if (input.contains("tags") &&
        !root.At("tags").ReadArray(document.Tags.emplace(),
                                   [](const Reader& at, std::string& tag)
                                   {
                                       return at.ReadUtf8(tag) &&
                                              ((!tag.empty() && !tag.starts_with('.') && !tag.ends_with('.') &&
                                                !tag.contains("..") && !tag.contains('\0')) ||
                                               at.Fail(ContentIssueReason::kInvalidValue));
                                   }))
    {
        return std::unexpected(std::move(failure));
    }
    return document;
}
} // namespace

std::expected<FieldSchema, ContentIssue> DecodeSceneSchema(std::string_view bytes)
{
    if (bytes.size() > kMaxSceneSourceBytes)
    {
        ContentIssue issue{};
        issue.Reason = ContentIssueReason::kInvalidStructure;
        return std::unexpected(std::move(issue));
    }
    const auto json = ParseSceneJson(bytes, kMaxSchemaDepth, kMaxSchemaValues);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    std::vector<SchemaComponent> components;
    ContentIssue issue{};
    const Reader reader(&*json, issue);
    if (!reader.RequireObject() || !reader.At("version").ReadVersion(kSchemaVersion) ||
        !reader.At("components")
             .ReadArray(components,
                        [](const Reader& at, SchemaComponent& component)
                        {
                            return at.RequireObject() && at.At("id").ReadId(component.Id) &&
                                   at.At("fields").ReadArray(component.Fields, ReadSchemaField);
                        }))
    {
        return std::unexpected(std::move(issue));
    }
    auto schema = BuiltinSceneSchema();
    for (const auto& component : components)
    {
        const auto [entry, added] = schema.try_emplace(component.Id);
        if (!added)
        {
            issue.Reason = ContentIssueReason::kDuplicateIdentity;
            issue.Component = component.Id;
            return std::unexpected(std::move(issue));
        }
        for (const auto& field : component.Fields)
        {
            if (!entry->second.emplace(field.Id, field.Description).second)
            {
                issue.Reason = ContentIssueReason::kDuplicateIdentity;
                issue.Component = component.Id;
                issue.Field = field.Id;
                return std::unexpected(std::move(issue));
            }
        }
    }
    return schema;
}

std::expected<SceneDocument, ContentIssue> DecodeSceneSource(const Json& document)
{
    auto decoded = DecodeJson(document);
    if (decoded)
    {
        if (auto extra = UnknownField(document, WriteAuthorDocument(*decoded), Json::json_pointer{}))
        {
            ContentIssue issue{};
            issue.Reason = ContentIssueReason::kUnknownField;
            issue.Path = std::move(*extra);
            issue.Document = decoded->Asset;
            issue.SourceAsset = decoded->Asset;
            return std::unexpected(std::move(issue));
        }
    }
    return decoded;
}

std::expected<SceneDocument, ContentIssue> DecodeSceneDocument(std::string_view bytes)
{
    if (bytes.size() > kMaxSceneSourceBytes)
    {
        ContentIssue issue{};
        issue.Reason = ContentIssueReason::kInvalidStructure;
        return std::unexpected(std::move(issue));
    }
    const auto parsed = ParseSceneJson(bytes, 128);
    if (!parsed)
    {
        return std::unexpected(parsed.error());
    }
    return DecodeSceneSource(*parsed);
}

std::expected<std::string, ContentIssue> EncodeSceneDocument(const SceneDocument& document)
{
    const auto output = WriteAuthorDocument(document);
    if (auto validated = DecodeJson(output); !validated)
    {
        return std::unexpected(std::move(validated.error()));
    }
    auto bytes = output.dump();
    if (bytes.size() > kMaxSceneSourceBytes)
    {
        ContentIssue issue{};
        issue.Reason = ContentIssueReason::kInvalidStructure;
        issue.Document = document.Asset;
        return std::unexpected(std::move(issue));
    }
    return bytes;
}

std::expected<SceneDocument, ContentIssue> DecodeSceneDocumentValue(const Json& document)
{
    return DecodeJson(document);
}

Json EncodeSceneDocumentValue(const SceneDocument& document)
{
    return {
        {"version", kAuthorVersion},
        {"kind", WriteKind(document.Kind, kDocumentKinds)},
        {"asset", WriteId(document.Asset)},
        {"nodes", WriteArray(document.Nodes, WriteNode)},
        {"placements", WriteArray(document.Placements, WritePlacement)},
        {"overrides", WriteArray(document.Overrides, WriteOverride)},
    };
}
} // namespace pg::scene::detail
