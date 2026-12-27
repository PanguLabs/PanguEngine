#include "AssetRegistryView.h"
#include <AssetAnalysisTypes.h>
#include <AssetRegistry.h>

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
} // namespace pg::editor
