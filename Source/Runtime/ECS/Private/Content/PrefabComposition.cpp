#include "PrefabComposition.h"

#include "SceneBuiltinValues.h"
#include "SceneContentUtf8.h"

#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace pg::scene::detail
{
namespace
{
using PlacementPath = std::vector<PlacementId>;
using Reason = ContentIssueReason;
using Json = nlohmann::json;

struct EffectiveField
{
    FieldRecipe Recipe;
    std::optional<ReferenceTarget> AuthoredTarget;
    PlacementPath Scope;
    ContentIssue Location;
};

struct FieldState
{
    ValueTypeId DeclaredType;
    std::optional<EffectiveField> Effective;
};

using FieldStates = std::map<FieldId, FieldState>;

struct NodeState
{
    PlacementPath Instance;
    NodeRecipe Recipe;
    std::map<ComponentId, FieldStates> Components;
};

struct PlacementContext
{
    AssetId Asset;
    AssetId Document;
    std::optional<DocumentKind> ExpectedKind;
    PlacementPath Path;
    PlacementPath Instance;
    std::optional<ObjectKey> Parent;
};

struct DocumentFrame
{
    const SceneDocument* Source;
    PlacementContext Context;
    std::size_t NextChild{};
};

struct StartupNode
{
    std::vector<const StartupDependency*> Needs;
    std::vector<const StartupDependency*> RequiredBy;
    std::size_t Unmet{};
};

using StartupGraph = std::map<PlacementPath, StartupNode>;

ObjectKey InDocument(PlacementPath scope, const ReferenceTarget& reference)
{
    if (reference.TopPlacement)
    {
        scope.push_back(*reference.TopPlacement);
    }
    scope.append_range(reference.Object.Placements);
    return {.Placements = std::move(scope), .Node = reference.Object.Node};
}

ObjectKey InInstance(const ObjectKey& object, const PlacementPath& instance)
{
    const auto relative = std::span{object.Placements}.subspan(instance.size());
    return {.Placements = std::vector<PlacementId>(relative.begin(), relative.end()), .Node = object.Node};
}

ResolvedTarget ToTarget(const ObjectKey& object, const NodeState& node)
{
    return {.Instance = node.Instance, .Object = InInstance(object, node.Instance)};
}

ContentIssue AtPlacement(AssetId document, AssetId source, const PlacementPath& path)
{
    ContentIssue location{};
    location.Document = document;
    location.SourceAsset = source;
    location.Placements = path;
    return location;
}

ContentIssue AtField(AssetId document, AssetId source, const FieldKey& key)
{
    auto location = AtPlacement(document, source, key.Object.Placements);
    location.Node = key.Object.Node;
    location.Component = key.Component;
    location.Field = key.Field;
    return location;
}

std::expected<FieldRecipe, Reason> ReadLiteral(FieldId field, const FieldDescription& description,
                                               const std::string& json)
{
    if (description.Kind != FieldKind::kValue && description.Kind != FieldKind::kResource)
    {
        return std::unexpected(Reason::kIncompatibleField);
    }
    if (json.contains('\0'))
    {
        return std::unexpected(Reason::kInvalidValue);
    }
    if (description.Kind == FieldKind::kValue)
    {
        if (description.Type == kSceneAffineType ? !ReadSceneAffine(json) : !Json::accept(json))
        {
            return std::unexpected(Reason::kInvalidValue);
        }
        return FieldRecipe{.Id = field, .Type = description.Type, .Data = json};
    }
    const auto parsed = Json::parse(json, nullptr, false);
    const auto* key = parsed.get_ptr<const std::string*>();
    if (key == nullptr || key->empty() || key->contains('\0'))
    {
        return std::unexpected(Reason::kInvalidValue);
    }
    return FieldRecipe{.Id = field, .Type = description.Type, .Data = ResourceKey{.Value = *key}};
}

std::expected<FieldRecipe, Reason> ReadReference(FieldId field, const FieldDescription& description,
                                                 const ReferenceValue& reference)
{
    const bool required = description.Kind == FieldKind::kRequiredReference;
    const bool external = reference.Kind == ReferenceKind::kExternal;
    const auto expected = required ? ReferenceKind::kRequired : ReferenceKind::kNullable;
    if ((!required && description.Kind != FieldKind::kNullableReference) || (!external && reference.Kind != expected))
    {
        return std::unexpected(Reason::kIncompatibleField);
    }
    if (external ? (reference.Target || reference.ExternalBinding.empty() || reference.ExternalBinding.contains('\0') ||
                    !IsValidUtf8(reference.ExternalBinding))
                 : !reference.ExternalBinding.empty())
    {
        return std::unexpected(Reason::kInvalidValue);
    }
    if (reference.Target)
    {
        const auto& [top, object] = *reference.Target;
        if ((top && !top->IsValid()) || !object.Node.IsValid() ||
            !std::ranges::all_of(object.Placements, &PlacementId::IsValid))
        {
            return std::unexpected(Reason::kInvalidIdentity);
        }
    }
    return FieldRecipe{
        .Id = field,
        .Type = description.Type,
        .Data =
            ReferenceRecipe{
                .Required = required,
                .Target = {},
                .ExternalBinding = reference.ExternalBinding,
                .TargetComponent = description.TargetComponent,
            },
    };
}

class Composer
{
public:
    Composer(ContentSource& source, const FieldSchema& schema)
        : Source(&source)
        , Schema(&schema)
    {
    }

    [[nodiscard]] Composition Run(AssetId root);

private:
    using Documents = std::map<AssetId, std::expected<SceneDocument, ContentIssue>>;
    using Nodes = std::map<ObjectKey, NodeState>;
    using Dependencies = std::map<StartupDependency, ContentIssue>;

    void AddIssue(Reason reason, ContentIssue location);
    [[nodiscard]] const SceneDocument* ReadDocument(const PlacementContext& context);
    [[nodiscard]] bool Enter(PlacementContext context, std::vector<DocumentFrame>& stack);
    void Expand(AssetId root);
    void AddNodes(const SceneDocument& document, const PlacementContext& context);
    void CheckParents(const PlacementContext& context, const std::map<NodeId, const DocumentNode*>& declared);
    void AddComponents(const DocumentNode& source, const ObjectKey& key, NodeState& node);
    void SetField(FieldState& field, const FieldValue& value, const FieldDescription& description,
                  const PlacementPath& scope, ContentIssue location);
    void ApplyOverrides(const SceneDocument& document, const PlacementPath& scope);
    [[nodiscard]] AssetId SourceAsset(PlacementPath path) const;
    void ResolveFields();
    void ResolveReference(const NodeState& node, EffectiveField& field, ReferenceRecipe& reference);
    void SortInstances();
    void ReportStartupCycles(const StartupGraph& graph);

    ContentSource* Source;
    const FieldSchema* Schema;
    Documents Loaded;
    std::set<AssetId> Active;
    std::map<PlacementPath, AssetId> PlacedAssets;
    std::map<PlacementPath, InstanceRecipe> Instances;
    Nodes Objects;
    Dependencies StartupEdges;
    Composition Result;
};

void Composer::AddIssue(Reason reason, ContentIssue location)
{
    location.Reason = reason;
    Result.Issues.push_back(std::move(location));
}

const SceneDocument* Composer::ReadDocument(const PlacementContext& context)
{
    auto location = AtPlacement(context.Document, context.Asset, context.Path);
    if (!context.Asset.IsValid())
    {
        AddIssue(Reason::kInvalidIdentity, std::move(location));
        return nullptr;
    }
    if (Active.contains(context.Asset))
    {
        AddIssue(Reason::kPlacementCycle, std::move(location));
        return nullptr;
    }

    auto loaded = Loaded.find(context.Asset);
    if (loaded == Loaded.end())
    {
        loaded = Loaded.emplace(context.Asset, Source->Read(context.Asset)).first;
    }
    const auto& document = loaded->second;
    if (!document)
    {
        auto issue = document.error();
        issue.Document = issue.Document.IsValid() ? issue.Document : context.Document;
        issue.SourceAsset = issue.SourceAsset.IsValid() ? issue.SourceAsset : context.Asset;
        issue.Placements.insert_range(issue.Placements.begin(), context.Path);
        Result.Issues.push_back(std::move(issue));
        return nullptr;
    }
    if (document->Asset != context.Asset)
    {
        AddIssue(Reason::kAssetMismatch, std::move(location));
        return nullptr;
    }
    if ((document->Kind != DocumentKind::kScene && document->Kind != DocumentKind::kPrefab) ||
        (context.ExpectedKind && *context.ExpectedKind != document->Kind))
    {
        AddIssue(Reason::kInvalidKind, std::move(location));
        return nullptr;
    }
    return &*document;
}

bool Composer::Enter(PlacementContext context, std::vector<DocumentFrame>& stack)
{
    const auto* document = ReadDocument(context);
    if (document == nullptr)
    {
        return false;
    }
    if (context.Path.empty() || document->Kind == DocumentKind::kScene)
    {
        std::optional<ResolvedTarget> anchor;
        if (context.Parent)
        {
            anchor = ToTarget(*context.Parent, Objects.at(*context.Parent));
            auto location = AtPlacement(context.Document, context.Asset, context.Path);
            location.Target =
                ReferenceTarget{.TopPlacement = {}, .Object = {.Placements = {}, .Node = context.Parent->Node}};
            StartupEdges.emplace(
                StartupDependency{.Instance = context.Path, .Cause = PlacementAnchor{}, .Target = *anchor},
                std::move(location));
            context.Parent.reset();
        }
        context.Instance = context.Path;
        Instances.emplace(context.Instance, InstanceRecipe{
                                                .Placement = context.Instance,
                                                .Asset = context.Asset,
                                                .Anchor = std::move(anchor),
                                                .Nodes = {},
                                            });
    }
    Active.insert(context.Asset);
    AddNodes(*document, context);
    stack.push_back({.Source = document, .Context = std::move(context)});
    return true;
}

void Composer::Expand(AssetId root)
{
    std::vector<DocumentFrame> stack;
    PlacedAssets.emplace(PlacementPath{}, root);
    if (!Enter({.Asset = root, .Document = root, .ExpectedKind = {}, .Path = {}, .Instance = {}, .Parent = {}}, stack))
    {
        return;
    }
    while (!stack.empty())
    {
        auto& frame = stack.back();
        if (frame.NextChild == frame.Source->Placements.size())
        {
            ApplyOverrides(*frame.Source, frame.Context.Path);
            Active.erase(frame.Context.Asset);
            stack.pop_back();
            continue;
        }

        const auto& placement = frame.Source->Placements.at(frame.NextChild++);
        PlacementContext child{
            .Asset = placement.Asset,
            .Document = frame.Source->Asset,
            .ExpectedKind = {},
            .Path = frame.Context.Path,
            .Instance = frame.Context.Instance,
            .Parent = {},
        };
        child.Path.push_back(placement.Id);
        auto location = AtPlacement(child.Document, child.Asset, child.Path);
        if (!placement.Id.IsValid())
        {
            AddIssue(Reason::kInvalidIdentity, std::move(location));
            continue;
        }
        if (!PlacedAssets.try_emplace(child.Path, placement.Asset).second)
        {
            AddIssue(Reason::kDuplicateIdentity, std::move(location));
            continue;
        }
        switch (placement.Kind)
        {
        case PlacementKind::kPrefab:
            child.ExpectedKind = DocumentKind::kPrefab;
            child.Parent = frame.Context.Parent;
            break;
        case PlacementKind::kScene:
            child.ExpectedKind = DocumentKind::kScene;
            break;
        default:
            AddIssue(Reason::kInvalidKind, std::move(location));
            continue;
        }
        if (placement.Parent)
        {
            ObjectKey parent{.Placements = frame.Context.Path, .Node = *placement.Parent};
            if (Objects.contains(parent))
            {
                child.Parent = std::move(parent);
            }
            else
            {
                location.Node = *placement.Parent;
                AddIssue(Reason::kMissingParent, std::move(location));
                child.Parent.reset();
            }
        }
        static_cast<void>(Enter(std::move(child), stack));
    }
}

void Composer::AddNodes(const SceneDocument& document, const PlacementContext& context)
{
    std::map<NodeId, const DocumentNode*> declared;
    for (const auto& source : document.Nodes)
    {
        const ObjectKey key{.Placements = context.Path, .Node = source.Id};
        auto location = AtPlacement(document.Asset, document.Asset, context.Path);
        location.Node = source.Id;
        if (!source.Id.IsValid())
        {
            AddIssue(Reason::kInvalidIdentity, location);
            continue;
        }
        if (!declared.try_emplace(source.Id, &source).second)
        {
            AddIssue(Reason::kDuplicateIdentity, location);
            continue;
        }
        NodeRecipe recipe{
            .Key = InInstance(key, context.Instance),
            .SourceAsset = document.Asset,
            .Name = source.Name,
            .Parent = {},
            .Components = {},
        };
        if (source.Parent)
        {
            recipe.Parent = ObjectKey{.Placements = recipe.Key.Placements, .Node = *source.Parent};
        }
        else if (context.Parent)
        {
            recipe.Parent = InInstance(*context.Parent, context.Instance);
        }
        auto& node =
            Objects.emplace(key, NodeState{.Instance = context.Instance, .Recipe = std::move(recipe), .Components = {}})
                .first->second;
        AddComponents(source, key, node);
    }
    CheckParents(context, declared);
}

void Composer::CheckParents(const PlacementContext& context, const std::map<NodeId, const DocumentNode*>& declared)
{
    std::set<NodeId> checked;
    for (const auto& [id, declaration] : declared)
    {
        std::set<NodeId> chain;
        const auto* node = declaration;
        while (!checked.contains(node->Id) && node->Parent)
        {
            chain.insert(node->Id);
            const auto parent = declared.find(*node->Parent);
            if (parent == declared.end() || chain.contains(*node->Parent))
            {
                const ObjectKey key{.Placements = context.Path, .Node = node->Id};
                auto& recipe = Objects.at(key).Recipe;
                recipe.Parent.reset();
                auto location = AtPlacement(context.Asset, context.Asset, context.Path);
                location.Node = node->Id;
                location.Target =
                    ReferenceTarget{.TopPlacement = {}, .Object = {.Placements = {}, .Node = *node->Parent}};
                AddIssue(parent == declared.end() ? Reason::kMissingParent : Reason::kParentCycle, std::move(location));
                break;
            }
            node = parent->second;
        }
        checked.merge(chain);
    }
}

void Composer::AddComponents(const DocumentNode& source, const ObjectKey& key, NodeState& node)
{
    std::set<ComponentId> declaredComponents;
    for (const auto& component : source.Components)
    {
        const auto asset = node.Recipe.SourceAsset;
        auto location = AtField(asset, asset, {.Object = key, .Component = component.Id, .Field = {}});
        if (!component.Id.IsValid() || !declaredComponents.insert(component.Id).second)
        {
            AddIssue(component.Id.IsValid() ? Reason::kDuplicateIdentity : Reason::kInvalidIdentity,
                     std::move(location));
            continue;
        }
        const auto description = Schema->find(component.Id);
        if (description == Schema->end())
        {
            AddIssue(Reason::kUnknownComponent, std::move(location));
            continue;
        }
        auto& fields = node.Components[component.Id];
        for (const auto& initial : component.Fields)
        {
            location.Field = initial.Id;
            if (!initial.Id.IsValid())
            {
                AddIssue(Reason::kInvalidIdentity, location);
                continue;
            }
            const auto [field, inserted] =
                fields.try_emplace(initial.Id, FieldState{.DeclaredType = initial.Value.Type, .Effective = {}});
            if (!inserted)
            {
                AddIssue(Reason::kDuplicateIdentity, location);
                continue;
            }
            const auto entry = description->second.find(initial.Id);
            if (entry == description->second.end())
            {
                AddIssue(Reason::kUnknownField, location);
                continue;
            }
            SetField(field->second, initial.Value, entry->second, key.Placements, location);
        }
        for (const auto& [fieldId, field] : description->second)
        {
            if (field.MustBePresent && !fields.contains(fieldId))
            {
                location.Field = fieldId;
                AddIssue(Reason::kMissingField, location);
            }
        }
    }
}

void Composer::SetField(FieldState& field, const FieldValue& value, const FieldDescription& description,
                        const PlacementPath& scope, ContentIssue location)
{
    if (!value.Type.IsValid() || value.Type != field.DeclaredType || value.Type != description.Type)
    {
        AddIssue(Reason::kIncompatibleField, std::move(location));
        return;
    }
    const auto* reference = std::get_if<ReferenceValue>(&value.Data);
    auto recipe = DecodeSceneField(location.Field, description, value);
    if (reference != nullptr)
    {
        location.Target = reference->Target;
    }
    if (!recipe)
    {
        AddIssue(recipe.error(), std::move(location));
        return;
    }
    field.Effective = EffectiveField{
        .Recipe = std::move(*recipe),
        .AuthoredTarget = location.Target,
        .Scope = reference == nullptr ? PlacementPath{} : scope,
        .Location = std::move(location),
    };
}

AssetId Composer::SourceAsset(PlacementPath path) const
{
    while (!path.empty())
    {
        if (const auto placed = PlacedAssets.find(path); placed != PlacedAssets.end())
        {
            return placed->second;
        }
        path.pop_back();
    }
    return {};
}

void Composer::ApplyOverrides(const SceneDocument& document, const PlacementPath& scope)
{
    std::set<FieldKey> applied;
    for (const auto& record : document.Overrides)
    {
        auto key = record.Key;
        key.Object = InDocument(scope, {.TopPlacement = record.TopPlacement, .Object = record.Key.Object});
        auto location = AtField(document.Asset, SourceAsset(key.Object.Placements), key);
        if (!applied.insert(key).second)
        {
            AddIssue(Reason::kDuplicateOverride, std::move(location));
            continue;
        }
        const auto node = Objects.find(key.Object);
        if (node != Objects.end())
        {
            const auto component = node->second.Components.find(key.Component);
            if (component != node->second.Components.end())
            {
                const auto field = component->second.find(key.Field);
                if (field != component->second.end())
                {
                    const auto& fields = Schema->at(key.Component);
                    const auto description = fields.find(key.Field);
                    if (description == fields.end())
                    {
                        AddIssue(Reason::kUnknownField, std::move(location));
                    }
                    else
                    {
                        SetField(field->second, record.OriginalValue, description->second, scope, std::move(location));
                    }
                    continue;
                }
            }
        }
        AddIssue(Reason::kMissingOverrideTarget, std::move(location));
    }
}

void Composer::ResolveFields()
{
    // 所有对象先入表。普通引用不依赖节点的遍历顺序。
    for (auto& [key, node] : Objects)
    {
        for (auto& [id, fields] : node.Components)
        {
            ComponentRecipe component{.Id = id, .Fields = {}};
            for (auto& [fieldId, field] : fields)
            {
                if (!field.Effective)
                {
                    continue;
                }
                auto& effective = *field.Effective;
                if (auto* reference = std::get_if<ReferenceRecipe>(&effective.Recipe.Data); reference != nullptr)
                {
                    ResolveReference(node, effective, *reference);
                }
                component.Fields.push_back(std::move(effective.Recipe));
            }
            node.Recipe.Components.push_back(std::move(component));
        }
        Instances.at(node.Instance).Nodes.push_back(std::move(node.Recipe));
    }
}

void Composer::ResolveReference(const NodeState& node, EffectiveField& field, ReferenceRecipe& reference)
{
    if (!reference.ExternalBinding.empty())
    {
        return;
    }
    ObjectKey key{};
    auto found = Objects.end();
    if (field.AuthoredTarget)
    {
        key = InDocument(field.Scope, *field.AuthoredTarget);
        found = Objects.find(key);
    }
    if (found == Objects.end())
    {
        if (reference.Required)
        {
            AddIssue(Reason::kUnresolvedReference, field.Location);
        }
        return;
    }
    if (reference.TargetComponent && !found->second.Components.contains(*reference.TargetComponent))
    {
        AddIssue(Reason::kReferenceTypeMismatch, field.Location);
        return;
    }
    reference.Target = ToTarget(key, found->second);
    if (reference.Required && node.Instance != found->second.Instance)
    {
        StartupEdges.emplace(
            StartupDependency{
                .Instance = node.Instance,
                .Cause =
                    FieldKey{
                        .Object = node.Recipe.Key,
                        .Component = field.Location.Component,
                        .Field = field.Recipe.Id,
                    },
                .Target = *reference.Target,
            },
            field.Location);
    }
}

void Composer::SortInstances()
{
    StartupGraph graph;
    std::set<PlacementPath> ready;
    for (const auto& [placement, instance] : Instances)
    {
        graph.try_emplace(placement);
        ready.insert(placement);
    }
    for (const auto& [edge, location] : StartupEdges)
    {
        Result.Recipe.Dependencies.push_back(edge);
        auto& start = graph.at(edge.Instance);
        start.Needs.push_back(&edge);
        ++start.Unmet;
        graph.at(edge.Target.Instance).RequiredBy.push_back(&edge);
        ready.erase(edge.Instance);
    }
    while (!ready.empty())
    {
        const auto next = ready.extract(ready.begin());
        const auto& placement = next.value();
        Result.Recipe.Instances.push_back(std::move(Instances.at(placement)));
        for (const auto* edge : graph.at(placement).RequiredBy)
        {
            if (--graph.at(edge->Instance).Unmet == 0)
            {
                ready.insert(edge->Instance);
            }
        }
    }
    ReportStartupCycles(graph);
    for (const auto& [placement, state] : graph)
    {
        if (state.Unmet != 0)
        {
            Result.Recipe.Instances.push_back(std::move(Instances.at(placement)));
        }
    }
}

void Composer::ReportStartupCycles(const StartupGraph& graph)
{
    struct Frame
    {
        const PlacementPath* Placement;
        const StartupDependency* Incoming;
        std::size_t NextEdge{};
    };
    std::set<PlacementPath> visited;
    std::map<PlacementPath, std::size_t> active;
    std::vector<Frame> stack;
    for (const auto& [placement, state] : graph)
    {
        if (state.Unmet == 0 || visited.contains(placement))
        {
            continue;
        }
        stack.push_back({.Placement = &placement, .Incoming = nullptr});
        active.emplace(placement, 0);
        while (!stack.empty())
        {
            auto& frame = stack.back();
            const auto& edges = graph.at(*frame.Placement).Needs;
            if (frame.NextEdge == edges.size())
            {
                visited.insert(*frame.Placement);
                active.erase(*frame.Placement);
                stack.pop_back();
                continue;
            }
            const auto* edge = edges.at(frame.NextEdge++);
            const auto& target = edge->Target.Instance;
            if (graph.at(target).Unmet == 0 || visited.contains(target))
            {
                continue;
            }
            const auto [position, inserted] = active.try_emplace(target, stack.size());
            if (inserted)
            {
                stack.push_back({.Placement = &target, .Incoming = edge});
                continue;
            }
            auto issue = StartupEdges.at(*edge);
            for (const auto& step : std::span{stack}.subspan(position->second + 1))
            {
                issue.DependencyCycle.push_back(*step.Incoming);
            }
            issue.DependencyCycle.push_back(*edge);
            AddIssue(Reason::kStartupCycle, std::move(issue));
        }
    }
}

Composition Composer::Run(AssetId root)
{
    Expand(root);
    ResolveFields();
    SortInstances();
    std::ranges::sort(Result.Issues, {},
                      [](const ContentIssue& issue)
                      {
                          return std::tie(issue.Document, issue.Placements, issue.SourceAsset, issue.Node,
                                          issue.Component, issue.Field, issue.Reason, issue.Path, issue.Target,
                                          issue.DependencyCycle);
                      });
    return std::move(Result);
}
} // namespace

std::expected<FieldRecipe, ContentIssueReason> DecodeSceneField(FieldId field, const FieldDescription& description,
                                                                const FieldValue& value)
{
    if (!value.Type.IsValid() || value.Type != description.Type)
    {
        return std::unexpected(ContentIssueReason::kIncompatibleField);
    }
    if (const auto* reference = std::get_if<ReferenceValue>(&value.Data))
    {
        return ReadReference(field, description, *reference);
    }
    return ReadLiteral(field, description, std::get<std::string>(value.Data));
}

Composition ComposePrefab(AssetId root, ContentSource& source, const FieldSchema& schema)
{
    return Composer(source, schema).Run(root);
}
} // namespace pg::scene::detail
