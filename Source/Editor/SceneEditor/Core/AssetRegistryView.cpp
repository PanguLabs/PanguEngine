#include "AssetRegistryView.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <string>

namespace pg::editor
{
asset_tools::RefreshResult AssetRegistryView::Refresh(const asset_tools::ScanRequest& request)
{
    const asset_tools::AssetDomainInputs emptyDomains{};
    auto inspection = request;
    if (inspection.Analysis.Domains == nullptr)
    {
        inspection.Analysis.Domains = &emptyDomains;
    }
    if (inspection.Cache.Access == asset_tools::AssetCacheAccess::kBuildToolWrite)
    {
        inspection.Cache.Access = asset_tools::AssetCacheAccess::kReadOnly;
    }
    return Registry.Refresh(inspection);
}

const asset_tools::RefreshResult& AssetRegistryView::RefreshAuthor(const asset_tools::AuthorProject& project)
{
    Current = Refresh(project.Scan());
    if (!Current.Stale && Current.Snapshot)
    {
        Project = project;
        // 可信外部产品由 Stage 根据本轮交付清单核实。作者态保留本地行，但不能据此断言引用完整。
        if (project.RequiresExternalValidation())
        {
            Current.GlobalIssues.push_back({
                .Category = asset_tools::AssetIssueCategory::kInvalidExternalDeclaration,
                .Key = "/AssetStage.json",
                .Location = std::string(project.UnverifiedExternalLocation()),
                .RelatedIdentity = {},
                .Reason = "外部产品或提供方尚未验证，引用检查不完整",
            });
            Current.Issues.push_back(Current.GlobalIssues.back());
            Current.Statistics.IssueCount = Current.Issues.size();
        }
    }
    return Current;
}
} // namespace pg::editor
