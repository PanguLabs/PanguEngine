#pragma once

#include <AssetRegistry.h>

namespace pg::build
{
// 缓存目录与写权限由宿主显式提供。
[[nodiscard]] asset_tools::RefreshResult InspectAssets(const asset_tools::ScanRequest& request);
} // namespace pg::build
