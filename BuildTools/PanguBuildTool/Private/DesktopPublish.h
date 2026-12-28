#pragma once

#include <AssetCookSession.h>
#include <DerivedDataKey.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace pg::build
{
struct PreparedBatch;
struct StageRequest;
struct StageView;

struct PublishResult
{
    std::uint64_t Revision{};
    std::filesystem::path VersionRoot;
    std::string StateWarning;
};

enum class DesktopPublishPoint : std::uint8_t
{
    kWriteSupportMarker,
    kWriteSupportFile,
    kCopy,
    kSynchronize,
    kReplaceEntry,
    kVerifyTarget,
    kRevalidateInputs,
    kReopenFrameworkSources,
    kRecordPublication,
    kReceipt,
};

using DesktopPublishObserver = std::function<ddc::Result<void>(DesktopPublishPoint)>;

[[nodiscard]] ddc::Result<PublishResult> PublishDesktop(const StageView& view, const PreparedBatch& batch);
[[nodiscard]] ddc::Result<PublishResult> PublishDesktop(const StageView& view, const PreparedBatch& batch,
                                                        const StageRequest& request,
                                                        const DesktopPublishObserver& observe);

// 回退仅选择当前部署根中仍可逐项验证的保留版本。
[[nodiscard]] ddc::Result<PublishResult> SelectDesktopVersion(asset_tools::CookSession& session,
                                                              const PreparedBatch& batch);
} // namespace pg::build
