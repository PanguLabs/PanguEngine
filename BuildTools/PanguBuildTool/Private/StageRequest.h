#pragma once

#include "StageBatch.h"

#include <AssetIdentity.h>
#include <DerivedDataCache.h>
#include <WindowTypes.h>
#include <filesystem>
#include <functional>
#include <string_view>

namespace pg::build
{
[[nodiscard]] ddc::Result<window::Settings> ReadProjectAssetSettings(const std::filesystem::path& policy,
                                                                     const std::filesystem::path& root,
                                                                     asset_tools::AssetId id, std::string_view target);

struct StageRequestIdentity
{
    deployment::Identity Identity;
    std::filesystem::path WorkRoot;
    std::filesystem::path BuildRoot;
    deployment::Layout Layout{};
    asset_tools::CookMode Strategy{};
};

// 从原请求取得回执身份与构建目录。
[[nodiscard]] ddc::Result<StageRequestIdentity> ReadStageRequestIdentity(const std::filesystem::path& path,
                                                                         std::string_view batch);
[[nodiscard]] bool IsStageBatchId(std::string_view batch);

using StageRequestSink = std::function<ddc::Result<void>(const StageRequest&, const StageView&)>;
// 接收方在暂存回调内继续消费，同一轮 Cook 持有发布锁。
[[nodiscard]] ddc::Result<void> WithStageRequest(const std::filesystem::path& path, std::string_view batch,
                                                 const StageRequestSink& accept, CookReport* report = nullptr);
} // namespace pg::build
