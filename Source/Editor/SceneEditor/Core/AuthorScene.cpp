#include "AuthorScene.h"
#include "EditorAssetIndex.h"
#include "SceneWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <AuthorSceneAnalysis.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <set>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
[[nodiscard]] scene::ContentIssue Issue(scene::ContentIssueReason reason, scene::AssetId source)
{
    scene::ContentIssue issue{};
    issue.Reason = reason;
    issue.SourceAsset = source;
    return issue;
}

class AuthorSource final : public scene::ContentSource
{
public:
    AuthorSource(SceneWorkspace& workspace, const asset_tools::RegistrySnapshot& snapshot,
                 asset_tools::AnalysisContext context)
        : Workspace(&workspace)
        , Snapshot(&snapshot)
        , Context(context)
    {
    }
    [[nodiscard]] std::expected<scene::SceneDocument, scene::ContentIssue> Read(scene::AssetId asset) override
    {
        auto document = Workspace->Read(asset);
        if (!document)
        {
            return document;
        }
        const auto owners = Snapshot->FindSource(asset);
        if (owners.size() != 1)
        {
            return std::unexpected(Issue(scene::ContentIssueReason::kAssetMismatch, asset));
        }
        auto analysis = asset_tools::AnalyzeAuthorScene(std::move(*document), owners.front()->Analysis.Key, Context);
        if (!analysis)
        {
            return std::unexpected(std::move(analysis.error()));
        }
        if (!analysis->Scene)
        {
            return std::unexpected(Issue(scene::ContentIssueReason::kInvalidStructure, asset));
        }
        asset_tools::MarkSceneResources(*analysis->Scene, *analysis, Sites);
        return std::move(*analysis->Scene);
    }
    [[nodiscard]] auto References() const noexcept { return std::span<const asset_tools::ReferenceSite>(Sites); }

private:
    SceneWorkspace* Workspace;
    const asset_tools::RegistrySnapshot* Snapshot;
    asset_tools::AnalysisContext Context;
    std::vector<asset_tools::ReferenceSite> Sites;
};
} // namespace

scene::Composition ComposeAuthorScene(SceneWorkspace& workspace, scene::AssetId root, const EditorAssetIndex& index)
{
    const auto& snapshot = index.Disk().Snapshot;
    const auto* project = index.Author();
    if (!snapshot || project == nullptr ||
        (workspace.AuthorProjectId.IsValid() && workspace.AuthorProjectId != project->ProjectId()))
    {
        scene::Composition result{};
        result.Issues.push_back(Issue(scene::ContentIssueReason::kAssetMismatch, root));
        return result;
    }
    auto context = project->Scan().Analysis;
    context.SceneSchema = &workspace.Schema;
    AuthorSource source(workspace, *snapshot, context);
    auto composition = scene::Compose(root, source, workspace.Schema);
    if (const auto projected = asset_tools::ProjectSceneResources(composition, *snapshot, source.References());
        !projected)
    {
        auto issue = Issue(scene::ContentIssueReason::kUnresolvedReference, root);
        issue.Path = projected.error().Location;
        composition.Issues.push_back(std::move(issue));
        composition.Recipe = {};
    }
    return composition;
}

asset_tools::ProductId AuthorProduct(const scene::ResourceProduct& product) noexcept
{
    scene::AssetId id{};
    for (std::size_t i = 0; i < 8; ++i)
    {
        id.High = (id.High << 8U) | std::to_integer<std::uint64_t>(product.Asset.at(i));
        id.Low = (id.Low << 8U) | std::to_integer<std::uint64_t>(product.Asset.at(i + 8));
    }
    return {.Asset = id, .SubId = product.SubId};
}

std::vector<asset_tools::ProductId> PreviewRoots(const scene::Composition* scene)
{
    std::set<asset_tools::ProductId> roots;
    if (scene == nullptr)
    {
        return {};
    }
    for (const auto& instance : scene->Recipe.Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            for (const auto& component : node.Components)
            {
                for (const auto& field : component.Fields)
                {
                    const auto* key = std::get_if<scene::ResourceKey>(&field.Data);
                    if (key == nullptr || !key->Product || key->Product->Location == scene::ResourceLocation::kExternal)
                    {
                        continue;
                    }
                    roots.insert(AuthorProduct(*key->Product));
                }
            }
        }
    }
    return {roots.begin(), roots.end()};
}
} // namespace pg::editor
