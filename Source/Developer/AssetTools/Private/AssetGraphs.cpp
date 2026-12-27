#include "AssetGraphs.h"

#include "AssetDomains.h"
#include "MappingIdentity.h"
#include "PrefabComposition.h"
#include "SceneIssueFormat.h"

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools::detail
{
namespace
{
using EdgeIndex = std::map<GraphNode, std::vector<GraphEdge>>;
using ReferenceEdges = std::map<scene::FieldKey, const GraphEdge*>;
using GraphPath = std::vector<const GraphEdge*>;

[[nodiscard]] std::span<const GraphEdge> EdgesAt(const EdgeIndex& index, const GraphNode& node)
{
    const auto found = index.find(node);
    return found == index.end() ? std::span<const GraphEdge>{} : std::span<const GraphEdge>{found->second};
}

[[nodiscard]] auto EdgeOrder(const GraphEdge& edge)
{
    return std::tie(edge.From, edge.To, edge.Location, edge.Kind, edge.Policy.Load, edge.Policy.Scope,
                    edge.Policy.Location, edge.Resolution);
}

[[nodiscard]] bool IsPlacement(GraphEdgeKind kind)
{
    return kind == GraphEdgeKind::kPrefabPlacement || kind == GraphEdgeKind::kScenePlacement;
}

[[nodiscard]] bool Resolved(GraphResolution resolution)
{
    return resolution == GraphResolution::kMounted || resolution == GraphResolution::kExternal;
}

[[nodiscard]] bool IsResolvedPlacement(const GraphEdge& edge)
{
    return IsPlacement(edge.Kind) && Resolved(edge.Resolution);
}

[[nodiscard]] bool IsPlacementLink(const GraphEdge& edge)
{
    return edge.Kind == GraphEdgeKind::kProductDeclaration || IsResolvedPlacement(edge);
}

[[nodiscard]] GraphNode AuthorNode(const SourceAnalysis& source)
{
    if (source.Products.size() == 1U)
    {
        return source.Products.front().Id;
    }
    return SourceNode{.Id = source.Id};
}

[[nodiscard]] GraphEdgeKind ReferenceKind(const ReferenceSite& site)
{
    if (site.TargetKind == ReferenceTargetKind::kSource)
    {
        if (site.ExpectedKind == AssetKind::kPrefab)
        {
            return GraphEdgeKind::kPrefabPlacement;
        }
        if (site.ExpectedKind == AssetKind::kScene)
        {
            return GraphEdgeKind::kScenePlacement;
        }
    }
    return GraphEdgeKind::kReference;
}

[[nodiscard]] GraphEdge AuthorEdge(const RegistrySource& source, const ReferenceSite& site,
                                   const RegistryDomains* domains, std::span<const AssetIssue> issues)
{
    GraphEdge edge{
        .From = site.TargetKind == ReferenceTargetKind::kSource && !source.Analysis.Scene
                    ? GraphNode{SourceNode{.Id = source.Analysis.Id}}
                    : AuthorNode(source.Analysis),
        .To = site.TargetKind == ReferenceTargetKind::kSource ? GraphNode{SourceNode{.Id = site.Target.Asset}}
                                                              : GraphNode{site.Target},
        .Kind = ReferenceKind(site),
        .Location = {.Key = site.Key, .Pointer = site.Location, .Field = site.Field},
        .Policy = site.Policy,
    };
    if (domains == nullptr)
    {
        return edge;
    }

    edge.Resolution = GraphResolution::kRejected;
    if (std::ranges::any_of(issues, [&](const AssetIssue& issue)
                            { return issue.Key == site.Key && issue.Location == site.Location; }))
    {
        return edge;
    }
    if (const auto resolved = domains->Resolve(source, site))
    {
        edge.Resolution =
            std::holds_alternative<RegistryProduct>(*resolved) ? GraphResolution::kMounted : GraphResolution::kExternal;
    }
    return edge;
}

void AddEffective(AnalyzedProject& project, GraphEdge edge)
{
    if (edge.Policy.Scope == ReferenceScope::kEditorOnly)
    {
        return;
    }
    if (Resolved(edge.Resolution) && edge.Policy.Load == ReferenceLoad::kHard)
    {
        edge.Kind = GraphEdgeKind::kLoadWait;
        project.Load.push_back(edge);
        edge.Kind = GraphEdgeKind::kStrongOwnership;
        project.Ownership.push_back(edge);
        edge.Kind = GraphEdgeKind::kReference;
    }
    project.Effective.push_back(std::move(edge));
}

void AddBuildInputs(AnalyzedProject& project, const SourceAnalysis& source)
{
    const SourceNode consumer{.Id = source.Id};
    project.Build.push_back({
        .From = consumer,
        .To = FileNode{.Key = source.Key},
        .Kind = GraphEdgeKind::kReadInput,
        .Location = {.Key = source.Key},
    });
    for (const auto& input : source.AuxiliaryInputs)
    {
        project.Build.push_back({
            .From = consumer,
            .To = FileNode{.Key = input.File.Key},
            .Kind = GraphEdgeKind::kReadInput,
            .Location = {.Key = source.Key, .Pointer = input.Location},
        });
    }
    if (const auto& setting = source.EffectiveSettings.MaxSize; setting && setting->Layer == SettingLayer::kProject)
    {
        project.Build.push_back({
            .From = consumer,
            .To = ProjectPolicyNode{.Key = setting->Key},
            .Kind = GraphEdgeKind::kReadInput,
            .Location = {.Key = setting->Key, .Pointer = setting->Location},
        });
    }
    for (const auto& product : source.Products)
    {
        const BuildTaskNode task{.Product = product.Id};
        project.Build.push_back({
            .From = product.Id,
            .To = task,
            .Kind = GraphEdgeKind::kBuildPrerequisite,
            .Location = {.Key = source.Key},
        });
        project.Build.push_back({
            .From = task,
            .To = consumer,
            .Kind = GraphEdgeKind::kBuildPrerequisite,
            .Location = {.Key = source.Key},
        });
    }
}

void AddProjectPolicy(AnalyzedProject& project, const AnalysisContext& context)
{
    for (const auto [index, mapping] : std::views::enumerate(context.InitialMappings))
    {
        if (const auto id = ParseAssetId(input::content::FormatMappingId(mapping.Id)))
        {
            project.Reference.push_back({
                .From = ProjectPolicyNode{.Key = std::string(context.ProjectPolicyKey)},
                .To = ProductId{.Asset = *id},
                .Kind = GraphEdgeKind::kInitialMapping,
                .Location =
                    {
                        .Key = std::string(context.ProjectPolicyKey),
                        .Pointer = "/input/initialMappings/" + std::to_string(index) + "/id",
                    },
            });
        }
    }
}

class CompositionInputs final : public scene::ContentSource
{
public:
    void Add(const scene::SceneDocument& source, std::string_view key, std::span<const GraphEdge> authored,
             const scene::FieldSchema& schema);
    [[nodiscard]] std::expected<scene::SceneDocument, scene::ContentIssue> Read(AssetId asset) override;
    [[nodiscard]] std::string_view Key(AssetId asset) const;
    [[nodiscard]] const GraphEdge* Site(std::string_view token) const;

private:
    void EncodeResource(scene::FieldValue& value, const scene::FieldKey& key, const scene::FieldSchema& schema,
                        const ReferenceEdges& fields);

    struct Document
    {
        scene::SceneDocument Value;
        std::string_view Key;
    };
    std::map<AssetId, Document> Documents;
    std::map<std::string, const GraphEdge*, std::less<>> Tokens;
};

void CompositionInputs::EncodeResource(scene::FieldValue& value, const scene::FieldKey& key,
                                       const scene::FieldSchema& schema, const ReferenceEdges& fields)
{
    const auto component = schema.find(key.Component);
    if (component == schema.end())
    {
        return;
    }
    const auto description = component->second.find(key.Field);
    if (description == component->second.end() || description->second.Kind != scene::FieldKind::kResource)
    {
        return;
    }
    if (auto* literal = std::get_if<std::string>(&value.Data))
    {
        // 合成器保留资源键。每个资源字面量在内存副本中换成内部标记，避免和作者值混用。
        if (const auto found = fields.find(key); found != fields.end())
        {
            const auto token = std::to_string(Tokens.size());
            Tokens.emplace(token, found->second);
            *literal = '"' + token + '"';
        }
        else
        {
            *literal = "\"invalid\"";
        }
    }
}

void CompositionInputs::Add(const scene::SceneDocument& source, std::string_view sourceKey,
                            std::span<const GraphEdge> authored, const scene::FieldSchema& schema)
{
    ReferenceEdges fields;
    std::set<scene::PlacementId> permitted;
    for (const auto& edge : authored)
    {
        if (IsPlacement(edge.Kind) && Resolved(edge.Resolution))
        {
            permitted.insert(edge.Location.Field.Object.Placements.front());
        }
        else if (edge.Kind == GraphEdgeKind::kReference && std::holds_alternative<ProductId>(edge.To))
        {
            fields.emplace(edge.Location.Field, &edge);
        }
    }

    auto document = source;
    std::erase_if(document.Placements,
                  [&](const scene::DocumentPlacement& placement) { return !permitted.contains(placement.Id); });
    for (auto& node : document.Nodes)
    {
        for (auto& component : node.Components)
        {
            for (auto& field : component.Fields)
            {
                EncodeResource(field.Value, {.Object = {.Node = node.Id}, .Component = component.Id, .Field = field.Id},
                               schema, fields);
            }
        }
    }
    for (auto& overrideRecord : document.Overrides)
    {
        auto key = overrideRecord.Key;
        key.Object.Placements.insert(key.Object.Placements.begin(), overrideRecord.TopPlacement);
        EncodeResource(overrideRecord.OriginalValue, key, schema, fields);
    }
    Documents.emplace(source.Asset, Document{.Value = std::move(document), .Key = sourceKey});
}

std::expected<scene::SceneDocument, scene::ContentIssue> CompositionInputs::Read(AssetId asset)
{
    if (const auto found = Documents.find(asset); found != Documents.end())
    {
        return found->second.Value;
    }
    return std::unexpected(
        scene::ContentIssue{.Reason = scene::ContentIssueReason::kMissingAsset, .SourceAsset = asset});
}

std::string_view CompositionInputs::Key(AssetId asset) const
{
    const auto found = Documents.find(asset);
    return found == Documents.end() ? std::string_view{} : found->second.Key;
}

const GraphEdge* CompositionInputs::Site(std::string_view token) const
{
    const auto found = Tokens.find(token);
    return found == Tokens.end() ? nullptr : found->second;
}

void AddComposedResources(AnalyzedProject& project, ProductId product, const scene::InstanceRecipe& instance,
                          const CompositionInputs& inputs)
{
    for (const auto& node : instance.Nodes)
    {
        for (const auto& component : node.Components)
        {
            for (const auto& field : component.Fields)
            {
                const auto* resource = std::get_if<scene::ResourceKey>(&field.Data);
                const auto* site = resource == nullptr ? nullptr : inputs.Site(resource->Value);
                if (site != nullptr)
                {
                    auto edge = *site;
                    auto& placements = edge.Location.Field.Object.Placements;
                    placements = instance.Placement;
                    placements.append_range(node.Key.Placements);
                    edge.From = product;
                    AddEffective(project, std::move(edge));
                }
            }
        }
    }
}

void ComposeSources(AnalyzedProject& project, std::span<const RegistrySource> sources,
                    const std::vector<std::size_t>& starts, const scene::FieldSchema& schema)
{
    CompositionInputs inputs;
    for (const auto [position, source] : std::views::enumerate(sources))
    {
        if (source.Analysis.Scene && source.Status != AssetStatus::kConflict)
        {
            const auto index = static_cast<std::size_t>(position);
            const auto start = starts.at(index);
            const auto authored = std::span{project.Reference}.subspan(start, starts.at(index + 1U) - start);
            inputs.Add(*source.Analysis.Scene, source.Analysis.Key, authored, schema);
        }
    }
    for (const auto& source : sources)
    {
        const auto& analysis = source.Analysis;
        if (!analysis.Scene || source.Status == AssetStatus::kConflict)
        {
            continue;
        }
        const auto composed = scene::detail::ComposePrefab(analysis.Id, inputs, schema);
        for (const auto& issue : composed.Issues)
        {
            // 合成问题归属当前根，包括经由其他文档进入的放置循环。
            project.Issues.push_back({
                .Category = AssetIssueCategory::kInvalidDocument,
                .Key = analysis.Key,
                .Location = issue.Path,
                .RelatedIdentity = analysis.Id,
                .Reason = scene::detail::FormatIssue(issue, inputs.Key(issue.Document), inputs.Key(issue.SourceAsset)),
            });
        }
        for (const auto& product : analysis.Products)
        {
            for (const auto& instance : composed.Recipe.Instances)
            {
                AddComposedResources(project, product.Id, instance, inputs);
            }
        }
    }
}

[[nodiscard]] std::string NodeName(const GraphNode& node)
{
    if (const auto* source = std::get_if<SourceNode>(&node))
    {
        return "Source " + FormatAssetId(source->Id);
    }
    if (const auto* product = std::get_if<ProductId>(&node))
    {
        return FormatAssetId(product->Asset) + "#" + std::to_string(product->SubId);
    }
    if (const auto* task = std::get_if<BuildTaskNode>(&node))
    {
        return "Task " + FormatAssetId(task->Product.Asset) + "#" + std::to_string(task->Product.SubId);
    }
    if (const auto* file = std::get_if<FileNode>(&node))
    {
        return file->Key;
    }
    return std::get<ProjectPolicyNode>(node).Key;
}

void ReportCycle(std::vector<AssetIssue>& issues, std::string_view graph, AssetIssueCategory category,
                 const GraphPath& cycle)
{
    const auto& first = *cycle.front();
    std::string reason = std::string(graph) + " 循环 " + NodeName(first.From);
    for (const auto* edge : cycle)
    {
        const auto& location = edge->Location;
        reason += " [" + location.Key + location.Pointer;
        if (!location.Field.Object.Placements.empty())
        {
            reason += " 放置 " + scene::detail::FormatPlacements(location.Field.Object.Placements);
        }
        reason += "] -> " + NodeName(edge->To);
    }
    const auto authored = std::ranges::find_if(cycle, [](const GraphEdge* edge)
                                               { return edge->Kind != GraphEdgeKind::kProductDeclaration; });
    const auto& anchor = authored == cycle.end() ? first : **authored;
    std::variant<std::monostate, AssetId, ProductId> related;
    if (const auto* product = std::get_if<ProductId>(&anchor.From))
    {
        related = *product;
    }
    else if (const auto* source = std::get_if<SourceNode>(&anchor.From))
    {
        related = source->Id;
    }
    issues.push_back({
        .Category = category,
        .Key = anchor.Location.Key,
        .Location = anchor.Location.Pointer,
        .RelatedIdentity = related,
        .Reason = std::move(reason),
    });
}

template <typename Select, typename Report>
void FindCycles(const EdgeIndex& outgoing, Select select, Report report, std::vector<const GraphNode*>* order = nullptr)
{
    struct Frame
    {
        const GraphNode* Node{};
        std::span<const GraphEdge> Edges;
        std::size_t Next{};
        const GraphEdge* Entry{};
    };
    std::map<GraphNode, std::size_t> active;
    std::set<GraphNode> visited;
    std::vector<Frame> stack;
    for (const auto& [node, edges] : outgoing)
    {
        if (visited.contains(node))
        {
            continue;
        }
        active.emplace(node, 0U);
        stack.push_back({.Node = &node, .Edges = edges});
        while (!stack.empty())
        {
            auto& frame = stack.back();
            if (frame.Next == frame.Edges.size())
            {
                if (order != nullptr)
                {
                    order->push_back(frame.Node);
                }
                visited.insert(*frame.Node);
                active.erase(*frame.Node);
                stack.pop_back();
                continue;
            }
            const auto& edge = frame.Edges.subspan(frame.Next++).front();
            if (!select(edge) || visited.contains(edge.To))
            {
                continue;
            }
            if (const auto found = active.find(edge.To); found != active.end())
            {
                if (order == nullptr)
                {
                    GraphPath cycle;
                    for (auto index = found->second + 1U; index < stack.size(); ++index)
                    {
                        cycle.push_back(stack.at(index).Entry);
                    }
                    cycle.push_back(&edge);
                    report(cycle);
                }
                continue;
            }
            active.emplace(edge.To, stack.size());
            stack.push_back({.Node = &edge.To, .Edges = EdgesAt(outgoing, edge.To), .Entry = &edge});
        }
    }
}

[[nodiscard]] GraphPath ClosePrefabCycle(const GraphEdge& first, const EdgeIndex& outgoing,
                                         const std::set<GraphNode>& component)
{
    std::map<GraphNode, const GraphEdge*> reached{{first.To, nullptr}};
    std::vector<const GraphNode*> pending{&first.To};
    for (std::size_t index = 0; index < pending.size() && !reached.contains(first.From); ++index)
    {
        for (const auto& edge : EdgesAt(outgoing, *pending.at(index)))
        {
            if (IsPlacementLink(edge) && component.contains(edge.To) && reached.emplace(edge.To, &edge).second)
            {
                pending.push_back(&edge.To);
            }
        }
    }

    GraphPath cycle;
    for (const auto* edge = reached.at(first.From); edge != nullptr; edge = reached.at(edge->From))
    {
        cycle.push_back(edge);
    }
    cycle.push_back(&first);
    std::ranges::reverse(cycle);
    return cycle;
}

void FindPrefabCycles(const EdgeIndex& outgoing, const EdgeIndex& incoming, std::vector<AssetIssue>& issues)
{
    std::vector<const GraphNode*> order;
    FindCycles(outgoing, IsPlacementLink, [](const GraphPath&) {}, &order);

    // 反图按完成顺序遍历可分出强连通分量。分量内任一 Prefab 放置边都存在返回路径。
    std::set<GraphNode> assigned;
    for (const auto* seed : order | std::views::reverse)
    {
        if (!assigned.insert(*seed).second)
        {
            continue;
        }
        std::set<GraphNode> component{*seed};
        std::vector<const GraphNode*> pending{seed};
        for (std::size_t index = 0; index < pending.size(); ++index)
        {
            for (const auto& edge : EdgesAt(incoming, *pending.at(index)))
            {
                if (IsPlacementLink(edge) && assigned.insert(edge.From).second)
                {
                    component.insert(edge.From);
                    pending.push_back(&edge.From);
                }
            }
        }
        for (const auto& node : component)
        {
            const auto edges = EdgesAt(outgoing, node);
            const auto first = std::ranges::find_if(edges,
                                                    [&](const GraphEdge& edge)
                                                    {
                                                        return edge.Kind == GraphEdgeKind::kPrefabPlacement &&
                                                               Resolved(edge.Resolution) && component.contains(edge.To);
                                                    });
            if (first != edges.end())
            {
                ReportCycle(issues, "Prefab", AssetIssueCategory::kPrefabRecursion,
                            ClosePrefabCycle(*first, outgoing, component));
                break;
            }
        }
    }
}

void IndexEdges(EdgeIndex& index, std::vector<GraphEdge> edges, bool collapseWaits = false)
{
    std::ranges::sort(edges, {}, EdgeOrder);
    const auto end =
        std::ranges::unique(edges, [&](const GraphEdge& lhs, const GraphEdge& rhs)
                            { return collapseWaits ? lhs.From == rhs.From && lhs.To == rhs.To : lhs == rhs; });
    for (auto& edge : std::ranges::subrange(edges.begin(), end.begin()))
    {
        index[edge.From].push_back(std::move(edge));
    }
}
} // namespace

AnalyzedProject AnalyzeGraphInputs(std::span<const RegistrySource> sources, const AnalysisContext& context,
                                   const RegistryDomains* domains,
                                   const std::vector<std::vector<AssetIssue>>& domainIssues)
{
    AnalyzedProject project;
    std::vector<std::size_t> starts;
    starts.reserve(sources.size() + 1U);
    for (const auto [index, source] : std::views::enumerate(sources))
    {
        starts.push_back(project.Reference.size());
        const auto& analysis = source.Analysis;
        if (analysis.Id.IsValid())
        {
            AddBuildInputs(project, analysis);
        }
        const auto issues = domainIssues.empty() ? std::span<const AssetIssue>{}
                                                 : std::span{domainIssues.at(static_cast<std::size_t>(index))};
        for (const auto& site : analysis.References)
        {
            auto edge = AuthorEdge(source, site, domains, issues);
            if (IsResolvedPlacement(edge))
            {
                auto input = edge;
                input.From = SourceNode{.Id = analysis.Id};
                input.Kind = GraphEdgeKind::kReadInput;
                project.Build.push_back(std::move(input));
            }
            if (domains != nullptr && !analysis.Scene && std::holds_alternative<ProductId>(edge.From) &&
                std::holds_alternative<ProductId>(edge.To))
            {
                AddEffective(project, edge);
            }
            project.Reference.push_back(std::move(edge));
        }
        if (analysis.Scene && analysis.Products.size() == 1U)
        {
            // 放置仍指向场景源，产品声明把它接到该场景的产品引用。授权仍按作者位置判断。
            project.Reference.push_back({
                .From = SourceNode{.Id = analysis.Id},
                .To = analysis.Products.front().Id,
                .Kind = GraphEdgeKind::kProductDeclaration,
                .Location = {.Key = analysis.Key, .Pointer = "/asset"},
            });
        }
    }
    starts.push_back(project.Reference.size());
    if (domains != nullptr)
    {
        const auto builtin = context.SceneSchema == nullptr ? scene::BuiltinSceneSchema() : scene::FieldSchema{};
        ComposeSources(project, sources, starts, context.SceneSchema == nullptr ? builtin : *context.SceneSchema);
    }
    AddProjectPolicy(project, context);
    return project;
}

GraphSet BuildGraphs(const AnalyzedProject& project)
{
    GraphSet result;
    result.Issues = project.Issues;
    const std::array edges{&project.Reference, &project.Build, &project.Load, &project.Ownership};
    constexpr std::array<std::string_view, 4> kNames{"Reference", "Build", "Load", "Ownership"};
    for (std::size_t index = 0; index < edges.size(); ++index)
    {
        const auto relation = static_cast<GraphRelation>(index);
        auto& graph = result.Relations.at(index);
        auto selected = *edges.at(index);
        if (relation == GraphRelation::kOwnership)
        {
            std::erase_if(selected, [](const GraphEdge& edge) { return edge.Kind == GraphEdgeKind::kWeakObservation; });
        }
        const bool collapseWaits = relation == GraphRelation::kLoad || relation == GraphRelation::kOwnership;
        IndexEdges(graph.Outgoing, std::move(selected), collapseWaits);
        for (const auto& [node, outgoing] : graph.Outgoing)
        {
            for (const auto& edge : outgoing)
            {
                graph.Incoming[edge.To].push_back(edge);
            }
        }
        FindCycles(
            graph.Outgoing,
            [relation](const GraphEdge& edge)
            {
                return relation != GraphRelation::kReference || edge.Kind == GraphEdgeKind::kProductDeclaration ||
                       (Resolved(edge.Resolution) && edge.Policy.Load == ReferenceLoad::kHard &&
                        edge.Kind != GraphEdgeKind::kPrefabPlacement);
            },
            [&](const GraphPath& cycle)
            { ReportCycle(result.Issues, kNames.at(index), AssetIssueCategory::kDependencyCycle, cycle); });
    }
    const auto& references = result.Relations.at(std::to_underlying(GraphRelation::kReference));
    FindPrefabCycles(references.Outgoing, references.Incoming, result.Issues);
    IndexEdges(result.Effective, project.Effective);
    return result;
}

std::span<const GraphEdge> GraphSet::Dependencies(const GraphNode& node, GraphRelation relation) const
{
    return EdgesAt(Relations.at(std::to_underlying(relation)).Outgoing, node);
}

std::span<const GraphEdge> GraphSet::Referencers(const GraphNode& node, GraphRelation relation) const
{
    return EdgesAt(Relations.at(std::to_underlying(relation)).Incoming, node);
}

std::vector<GraphImpact> GraphSet::Impact(const GraphNode& node, GraphRelation relation) const
{
    struct Step
    {
        const GraphEdge* Edge{};
        std::optional<std::size_t> Previous;
    };
    std::vector<Step> pending;
    std::set<GraphNode> visited{node};
    const auto visit = [&](const GraphNode& target, std::optional<std::size_t> previous)
    {
        for (const auto& edge : Referencers(target, relation))
        {
            if (visited.insert(edge.From).second)
            {
                pending.push_back({.Edge = &edge, .Previous = previous});
            }
        }
    };
    visit(node, {});
    for (std::size_t index = 0; index < pending.size(); ++index)
    {
        visit(pending.at(index).Edge->From, index);
    }

    std::vector<GraphImpact> result;
    result.reserve(pending.size());
    for (const auto& step : pending)
    {
        GraphImpact impact{.Node = step.Edge->From, .Path = {*step.Edge}};
        for (auto previous = step.Previous; previous; previous = pending.at(*previous).Previous)
        {
            impact.Path.push_back(*pending.at(*previous).Edge);
        }
        std::ranges::reverse(impact.Path);
        result.push_back(std::move(impact));
    }
    return result;
}

std::span<const GraphEdge> GraphSet::EffectiveReferences(ProductId id) const { return EdgesAt(Effective, id); }

std::vector<AssetIssue> GraphSet::TakeIssues() { return std::exchange(Issues, {}); }
} // namespace pg::asset_tools::detail
