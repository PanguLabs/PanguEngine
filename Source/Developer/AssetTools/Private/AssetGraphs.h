#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <array>
#include <map>
#include <span>
#include <vector>

namespace pg::asset_tools::detail
{
class RegistryDomains;

struct AnalyzedProject
{
    std::vector<GraphEdge> Reference;
    std::vector<GraphEdge> Build;
    std::vector<GraphEdge> Load;
    std::vector<GraphEdge> Ownership;
    std::vector<GraphEdge> Effective;
    std::vector<AssetIssue> Issues;
};

class GraphSet
{
public:
    [[nodiscard]] std::span<const GraphEdge> Dependencies(const GraphNode& node, GraphRelation relation) const;
    [[nodiscard]] std::span<const GraphEdge> Referencers(const GraphNode& node, GraphRelation relation) const;
    [[nodiscard]] std::vector<GraphImpact> Impact(const GraphNode& node, GraphRelation relation) const;
    [[nodiscard]] std::span<const GraphEdge> EffectiveReferences(ProductId id) const;
    [[nodiscard]] std::span<const AssetIssue> GetIssues() const { return Issues; }
    [[nodiscard]] std::vector<AssetIssue> TakeIssues();

private:
    friend GraphSet BuildGraphs(const AnalyzedProject& project);

    using EdgeIndex = std::map<GraphNode, std::vector<GraphEdge>>;
    struct Graph
    {
        EdgeIndex Outgoing;
        EdgeIndex Incoming;
    };
    std::array<Graph, 4> Relations;
    EdgeIndex Effective;
    std::vector<AssetIssue> Issues;
};

[[nodiscard]] AnalyzedProject AnalyzeGraphInputs(std::span<const RegistrySource> sources,
                                                 const AnalysisContext& context, const RegistryDomains* domains,
                                                 const std::vector<std::vector<AssetIssue>>& domainIssues);
[[nodiscard]] GraphSet BuildGraphs(const AnalyzedProject& project);
} // namespace pg::asset_tools::detail
