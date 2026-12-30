#include "SceneRecipeCodec.h"

#include "SceneBuiltinValues.h"
#include "SceneContentIdentity.h"
#include "SceneJson.h"

#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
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
constexpr std::string_view kMagic = "PanguSceneRecipe";
constexpr unsigned kRecipeVersion = 1;
constexpr std::size_t kMaxArray = std::size_t{64} * 1024;
constexpr std::size_t kMaxPlacementDepth = 64;
constexpr std::size_t kMaxJsonDepth = 64;
constexpr std::size_t kMaxJsonValues = std::size_t{1024} * 1024;
constexpr std::array<std::string_view, 3> kFieldKinds{"value", "reference", "resource"};

using Reason = ContentIssueReason;
using PlacementPath = std::vector<PlacementId>;
struct TargetRecord
{
    std::size_t Instance;
    std::size_t Node;
    std::set<ComponentId> Components;
};
using TargetIndices = std::map<ResolvedTarget, TargetRecord>;

enum class StoredFieldKind : std::uint8_t
{
    kValue,
    kReference,
    kResource,
};

std::unexpected<ContentIssue> Fail(Reason reason, std::string_view path = {})
{
    ContentIssue issue{};
    issue.Reason = reason;
    issue.Path = path;
    return std::unexpected(std::move(issue));
}

bool ReadObject(const Reader& reader, ObjectKey& key)
{
    return reader.RequireObject() && reader.At("placements").ReadIds(key.Placements, kMaxPlacementDepth) &&
           reader.At("node").ReadId(key.Node);
}

Json WriteObject(const ObjectKey& key)
{
    return {{"placements", WriteArray(key.Placements, WriteId<PlacementIdTag>)}, {"node", WriteId(key.Node)}};
}

bool ReadTarget(const Reader& reader, const SceneRecipe& recipe, ResolvedTarget& target)
{
    std::size_t instanceIndex{};
    std::size_t nodeIndex{};
    if (!reader.RequireArraySize(2) || !reader.At(0).ReadIndex(recipe.Instances.size(), instanceIndex))
    {
        return false;
    }
    const auto& instance = recipe.Instances.at(instanceIndex);
    if (!reader.At(1).ReadIndex(instance.Nodes.size(), nodeIndex))
    {
        return false;
    }
    target = {.Instance = instance.Placement, .Object = instance.Nodes.at(nodeIndex).Key};
    return true;
}

Json WriteTarget(const TargetIndices& indices, const ResolvedTarget& target)
{
    const auto found = indices.find(target);
    return found == indices.end() ? Json::array() : Json::array({found->second.Instance, found->second.Node});
}

bool ReadField(const Reader& reader, const SceneRecipe& recipe, FieldRecipe& field)
{
    StoredFieldKind kind{};
    if (!reader.RequireObject() || !reader.At("id").ReadId(field.Id) || !reader.At("type").ReadId(field.Type) ||
        !reader.At("kind").ReadKind(kind, kFieldKinds))
    {
        return false;
    }
    const auto data = reader.At("data");
    switch (kind)
    {
    case StoredFieldKind::kValue:
    {
        auto& value = field.Data.emplace<std::string>();
        if (!data.ReadUtf8(value))
        {
            return false;
        }
        JsonKeyCheck check(kMaxJsonDepth, false, kMaxJsonValues);
        return (!value.contains('\0') && Json::sax_parse(value, &check) &&
                (field.Type != kSceneAffineType || ReadSceneAffine(value))) ||
               data.Fail(Reason::kInvalidValue);
    }
    case StoredFieldKind::kReference:
    {
        auto& reference = field.Data.emplace<ReferenceRecipe>();
        if (!data.RequireObject() || !data.At("required").ReadBool(reference.Required) ||
            !data.At("binding").ReadUtf8(reference.ExternalBinding) ||
            !data.At("component").ReadOptionalId(reference.TargetComponent) ||
            !data.At("target").ReadOptional(reference.Target, [&](const Reader& at, ResolvedTarget& target)
                                            { return ReadTarget(at, recipe, target); }))
        {
            return false;
        }
        if (reference.ExternalBinding.contains('\0') || (reference.Target && !reference.ExternalBinding.empty()) ||
            (reference.Required && !reference.Target && reference.ExternalBinding.empty()))
        {
            return data.Fail(Reason::kInvalidValue);
        }
        return true;
    }
    case StoredFieldKind::kResource:
    {
        auto& resource = field.Data.emplace<ResourceKey>().Value;
        return data.ReadUtf8(resource) &&
               ((!resource.empty() && !resource.contains('\0')) || data.Fail(Reason::kInvalidValue));
    }
    }
    return data.Fail(Reason::kInvalidKind);
}

Json WriteField(const TargetIndices& indices, const FieldRecipe& field)
{
    Json data;
    if (const auto* value = std::get_if<std::string>(&field.Data); value != nullptr)
    {
        data = *value;
    }
    else if (const auto* reference = std::get_if<ReferenceRecipe>(&field.Data); reference != nullptr)
    {
        auto target = WriteOptional(reference->Target, [&](const auto& value) { return WriteTarget(indices, value); });
        data = {
            {"required", reference->Required},
            {"target", std::move(target)},
            {"binding", reference->ExternalBinding},
            {"component", WriteOptional(reference->TargetComponent, WriteId<ComponentIdTag>)},
        };
    }
    else
    {
        data = std::get<ResourceKey>(field.Data).Value;
    }
    return {
        {"id", WriteId(field.Id)},
        {"type", WriteId(field.Type)},
        {"kind", kFieldKinds.at(field.Data.index())},
        {"data", std::move(data)},
    };
}

bool ReadInstanceKeys(const Reader& reader, InstanceRecipe& instance)
{
    return reader.RequireObject() && reader.At("asset").ReadId(instance.Asset) &&
           reader.At("placement").ReadIds(instance.Placement, kMaxPlacementDepth) &&
           reader.At("nodes").ReadArray(
               instance.Nodes,
               [](const Reader& at, NodeRecipe& node)
               {
                   return at.RequireObject() && ReadObject(at.At("key"), node.Key) &&
                          at.At("source").ReadId(node.SourceAsset) && at.At("name").ReadUtf8(node.Name) &&
                          at.At("parent").ReadOptional(node.Parent, ReadObject);
               },
               kMaxArray);
}

bool ReadInstanceFields(const Reader& reader, const SceneRecipe& recipe, InstanceRecipe& instance)
{
    if (!reader.At("anchor").ReadOptional(instance.Anchor, [&](const Reader& at, ResolvedTarget& target)
                                          { return ReadTarget(at, recipe, target); }))
    {
        return false;
    }
    const auto nodes = reader.At("nodes");
    for (std::size_t node = 0; node < instance.Nodes.size(); ++node)
    {
        if (!nodes.At(node)
                 .At("components")
                 .ReadArray(
                     instance.Nodes.at(node).Components,
                     [&](const Reader& at, ComponentRecipe& component)
                     {
                         return at.RequireObject() && at.At("id").ReadId(component.Id) &&
                                at.At("fields").ReadArray(
                                    component.Fields, [&](const Reader& fieldAt, FieldRecipe& field)
                                    { return ReadField(fieldAt, recipe, field); }, kMaxArray);
                     },
                     kMaxArray))
        {
            return false;
        }
    }
    return true;
}

Json WriteComponent(const TargetIndices& indices, const ComponentRecipe& component)
{
    auto fields = WriteArray(component.Fields, [&](const FieldRecipe& field) { return WriteField(indices, field); });
    return {
        {"id", WriteId(component.Id)},
        {"fields", std::move(fields)},
    };
}

Json WriteNode(const TargetIndices& indices, const NodeRecipe& node)
{
    auto components = WriteArray(node.Components,
                                 [&](const ComponentRecipe& component) { return WriteComponent(indices, component); });
    return {
        {"key", WriteObject(node.Key)},
        {"source", WriteId(node.SourceAsset)},
        {"name", node.Name},
        {"parent", WriteOptional(node.Parent, WriteObject)},
        {"components", std::move(components)},
    };
}

Json WriteInstance(const TargetIndices& indices, const InstanceRecipe& instance)
{
    auto nodes = WriteArray(instance.Nodes, [&](const NodeRecipe& node) { return WriteNode(indices, node); });
    return {
        {"placement", WriteArray(instance.Placement, WriteId<PlacementIdTag>)},
        {"asset", WriteId(instance.Asset)},
        {"anchor", WriteOptional(instance.Anchor, [&](const auto& anchor) { return WriteTarget(indices, anchor); })},
        {"nodes", std::move(nodes)},
    };
}

bool ReadDependency(const Reader& reader, const SceneRecipe& recipe, StartupDependency& edge)
{
    if (!reader.RequireObject() || !reader.At("instance").ReadIds(edge.Instance, kMaxPlacementDepth) ||
        !ReadTarget(reader.At("target"), recipe, edge.Target))
    {
        return false;
    }
    const auto cause = reader.At("cause");
    if (cause.IsNull())
    {
        edge.Cause.emplace<PlacementAnchor>();
        return true;
    }
    auto& field = edge.Cause.emplace<FieldKey>();
    return cause.RequireObject() && ReadObject(cause.At("object"), field.Object) &&
           cause.At("component").ReadId(field.Component) && cause.At("field").ReadId(field.Field);
}

Json WriteDependency(const TargetIndices& indices, const StartupDependency& edge)
{
    Json cause;
    if (const auto* field = std::get_if<FieldKey>(&edge.Cause))
    {
        cause = {
            {"object", WriteObject(field->Object)},
            {"component", WriteId(field->Component)},
            {"field", WriteId(field->Field)},
        };
    }
    return {
        {"instance", WriteArray(edge.Instance, WriteId<PlacementIdTag>)},
        {"target", WriteTarget(indices, edge.Target)},
        {"cause", std::move(cause)},
    };
}

std::expected<TargetIndices, ContentIssue> IndexTargets(const SceneRecipe& recipe)
{
    if (recipe.Instances.size() > kMaxArray || recipe.Dependencies.size() > kMaxArray)
    {
        return Fail(Reason::kInvalidStructure, "/instances");
    }
    std::set<PlacementPath> placements;
    TargetIndices indices;
    for (std::size_t i = 0; i < recipe.Instances.size(); ++i)
    {
        const auto& instance = recipe.Instances.at(i);
        if (instance.Placement.size() > kMaxPlacementDepth || instance.Nodes.size() > kMaxArray)
        {
            return Fail(Reason::kInvalidStructure, "/instances");
        }
        if (!placements.insert(instance.Placement).second)
        {
            return Fail(Reason::kDuplicateIdentity, "/instances/placement");
        }
        for (std::size_t j = 0; j < instance.Nodes.size(); ++j)
        {
            const auto& node = instance.Nodes.at(j);
            if (node.Key.Placements.size() > kMaxPlacementDepth || node.Components.size() > kMaxArray)
            {
                return Fail(Reason::kInvalidStructure, "/instances/nodes");
            }
            const auto [record, added] = indices.try_emplace({.Instance = instance.Placement, .Object = node.Key},
                                                             TargetRecord{.Instance = i, .Node = j, .Components = {}});
            if (!added)
            {
                return Fail(Reason::kDuplicateIdentity, "/instances/nodes/key");
            }
            for (const auto& component : node.Components)
            {
                if (component.Fields.size() > kMaxArray)
                {
                    return Fail(Reason::kInvalidStructure, "/instances/nodes/components/fields");
                }
                for (const auto& field : component.Fields)
                {
                    if (const auto* key = std::get_if<ResourceKey>(&field.Data); key != nullptr && key->Product)
                    {
                        return Fail(Reason::kInvalidStructure, "/instances/nodes/components/fields/data");
                    }
                }
                if (!record->second.Components.insert(component.Id).second)
                {
                    return Fail(Reason::kDuplicateIdentity, "/instances/nodes/components/id");
                }
            }
        }
    }
    if (!placements.contains(PlacementPath{}))
    {
        return Fail(Reason::kInvalidStructure, "/instances");
    }
    return indices;
}

std::expected<void, ContentIssue> ValidateParents(const InstanceRecipe& instance, const TargetIndices& indices)
{
    std::set<const NodeRecipe*> visited;
    for (const auto& node : instance.Nodes)
    {
        std::set<const NodeRecipe*> chain;
        for (const auto* next = &node; !visited.contains(next);)
        {
            if (!chain.insert(next).second)
            {
                return Fail(Reason::kParentCycle, "/instances/nodes/parent");
            }
            if (!next->Parent)
            {
                break;
            }
            const auto parent = indices.find({.Instance = instance.Placement, .Object = *next->Parent});
            if (parent == indices.end())
            {
                return Fail(Reason::kMissingParent, "/instances/nodes/parent");
            }
            next = &instance.Nodes.at(parent->second.Node);
        }
        visited.merge(chain);
    }
    return {};
}

std::expected<void, ContentIssue> GatherReferences(const InstanceRecipe& instance, const TargetIndices& indices,
                                                   std::size_t index, const NodeRecipe& node,
                                                   std::set<StartupDependency>& dependencies)
{
    for (const auto& component : node.Components)
    {
        std::set<FieldId> fields;
        for (const auto& field : component.Fields)
        {
            if (!fields.insert(field.Id).second)
            {
                return Fail(Reason::kDuplicateIdentity, "/instances/nodes/components/fields/id");
            }
            const auto* reference = std::get_if<ReferenceRecipe>(&field.Data);
            if (reference == nullptr || !reference->Target)
            {
                continue;
            }
            const auto target = indices.find(*reference->Target);
            if (target == indices.end())
            {
                return Fail(Reason::kUnresolvedReference, "/instances/nodes/components/fields/data/target");
            }
            const auto targetInstance = target->second.Instance;
            if (reference->TargetComponent && !target->second.Components.contains(*reference->TargetComponent))
            {
                return Fail(Reason::kReferenceTypeMismatch, "/instances/nodes/components/fields/data/component");
            }
            if (reference->Required && targetInstance != index)
            {
                if (targetInstance > index)
                {
                    return Fail(Reason::kInvalidStructure, "/instances");
                }
                dependencies.insert({
                    .Instance = instance.Placement,
                    .Cause = FieldKey{.Object = node.Key, .Component = component.Id, .Field = field.Id},
                    .Target = *reference->Target,
                });
            }
        }
    }
    return {};
}

std::expected<void, ContentIssue> ValidateRecipe(const SceneRecipe& recipe)
{
    const auto indices = IndexTargets(recipe);
    if (!indices)
    {
        return std::unexpected(indices.error());
    }
    std::set<StartupDependency> dependencies;
    for (std::size_t i = 0; i < recipe.Instances.size(); ++i)
    {
        const auto& instance = recipe.Instances.at(i);
        if (instance.Anchor)
        {
            const auto target = indices->find(*instance.Anchor);
            if (instance.Placement.empty() || target == indices->end() || target->second.Instance >= i)
            {
                return Fail(Reason::kUnresolvedReference, "/instances/anchor");
            }
            dependencies.insert(
                {.Instance = instance.Placement, .Cause = PlacementAnchor{}, .Target = *instance.Anchor});
        }
        if (auto parents = ValidateParents(instance, *indices); !parents)
        {
            return parents;
        }
        for (const auto& node : instance.Nodes)
        {
            if (auto refs = GatherReferences(instance, *indices, i, node, dependencies); !refs)
            {
                return refs;
            }
        }
    }
    for (const auto& edge : recipe.Dependencies)
    {
        if (dependencies.erase(edge) != 1)
        {
            return Fail(Reason::kInvalidStructure, "/dependencies");
        }
    }
    return dependencies.empty() ? std::expected<void, ContentIssue>{}
                                : Fail(Reason::kInvalidStructure, "/dependencies");
}

std::expected<SceneRecipe, ContentIssue> ReadRecipe(const Json& json)
{
    ContentIssue issue{};
    const Reader reader(&json, issue);
    std::string magic;
    if (!reader.RequireObject() || !reader.At("magic").ReadString(magic))
    {
        return std::unexpected(std::move(issue));
    }
    if (magic != kMagic)
    {
        return Fail(Reason::kInvalidKind, "/magic");
    }
    SceneRecipe recipe;
    const auto instances = reader.At("instances");
    if (!reader.At("version").ReadVersion(kRecipeVersion) ||
        !instances.ReadArray(recipe.Instances, ReadInstanceKeys, kMaxArray))
    {
        return std::unexpected(std::move(issue));
    }
    for (std::size_t i = 0; i < recipe.Instances.size(); ++i)
    {
        if (!ReadInstanceFields(instances.At(i), recipe, recipe.Instances.at(i)))
        {
            return std::unexpected(std::move(issue));
        }
    }
    if (!reader.At("dependencies")
             .ReadArray(
                 recipe.Dependencies, [&](const Reader& at, StartupDependency& edge)
                 { return ReadDependency(at, recipe, edge); }, kMaxArray))
    {
        return std::unexpected(std::move(issue));
    }
    if (const auto checked = ValidateRecipe(recipe); !checked)
    {
        return std::unexpected(checked.error());
    }
    return recipe;
}
} // namespace

std::expected<std::string, ContentIssue> EncodeSceneRecipe(const SceneRecipe& recipe)
{
    const auto indices = IndexTargets(recipe);
    if (!indices)
    {
        return std::unexpected(indices.error());
    }
    auto instances =
        WriteArray(recipe.Instances, [&](const auto& instance) { return WriteInstance(*indices, instance); });
    auto dependencies =
        WriteArray(recipe.Dependencies, [&](const auto& edge) { return WriteDependency(*indices, edge); });
    const Json json = {
        {"magic", kMagic},
        {"version", kRecipeVersion},
        {"instances", std::move(instances)},
        {"dependencies", std::move(dependencies)},
    };
    if (auto checked = ReadRecipe(json); !checked)
    {
        return std::unexpected(std::move(checked).error());
    }
    auto bytes = json.dump();
    JsonKeyCheck check(kMaxJsonDepth, false, kMaxJsonValues);
    if (bytes.size() > kMaxSceneRecipeBytes || !Json::sax_parse(bytes, &check))
    {
        return Fail(Reason::kInvalidStructure);
    }
    return bytes;
}

std::expected<SceneRecipe, ContentIssue> DecodeSceneRecipe(std::string_view bytes)
{
    if (bytes.size() > kMaxSceneRecipeBytes)
    {
        return Fail(Reason::kInvalidStructure);
    }
    auto json = ParseSceneJson(bytes, kMaxJsonDepth, kMaxJsonValues);
    if (!json)
    {
        return std::unexpected(std::move(json).error());
    }
    return ReadRecipe(*json);
}
} // namespace pg::scene::detail
