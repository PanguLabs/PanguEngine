#pragma once

#include <AssetRegistry.h>

namespace pg::editor
{
class AssetRegistryView
{
public:
    [[nodiscard]] asset_tools::RefreshResult Refresh(const asset_tools::ScanRequest& request);

private:
    asset_tools::AssetRegistry Registry;
};
} // namespace pg::editor
