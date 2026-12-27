#include "AssetInspection.h"
#include <AssetAnalysisTypes.h>
#include <AssetRegistry.h>

namespace pg::build
{
asset_tools::RefreshResult InspectAssets(const asset_tools::ScanRequest& request)
{
    const asset_tools::AssetDomainInputs emptyDomains{};
    auto inspection = request;
    if (inspection.Analysis.Domains == nullptr)
    {
        inspection.Analysis.Domains = &emptyDomains;
    }
    asset_tools::AssetRegistry registry;
    return registry.Refresh(inspection);
}
} // namespace pg::build
