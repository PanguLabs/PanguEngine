#pragma once

#include "DesktopPublish.h"
#include "StageBatch.h"

#include <DerivedDataCache.h>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace pg::build
{
int RunAssetStage(std::span<const std::string_view> args, const DesktopPublishObserver& observe = {});
int RunVerifyStage(std::span<const std::string_view> args);
int RunRecoverIosReceipt(const std::filesystem::path& destination);
[[nodiscard]] std::string EncodeStageReceipt(const StageReceipt& receipt);
[[nodiscard]] ddc::Result<StageReceipt> ReadStageReceipt(const std::filesystem::path& path);
[[nodiscard]] ddc::Result<StageReceipt> RunStageRequest(const std::filesystem::path& path, std::string_view batch,
                                                        const DesktopPublishObserver& observe = {},
                                                        CookReport* report = nullptr);
} // namespace pg::build
