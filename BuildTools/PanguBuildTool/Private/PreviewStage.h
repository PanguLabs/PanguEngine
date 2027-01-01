#pragma once

#include "StageRequest.h"
#include <AssetIdentity.h>
#include <DerivedDataKey.h>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>

namespace pg::build
{
#ifdef _WIN32
inline constexpr std::string_view kPreviewPlatform = "Windows";
#elifdef __APPLE__
inline constexpr std::string_view kPreviewPlatform = "macOS";
#else
inline constexpr std::string_view kPreviewPlatform = "Linux";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
inline constexpr std::string_view kPreviewArchitecture = "arm64";
#else
inline constexpr std::string_view kPreviewArchitecture = "x64";
#endif
[[nodiscard]] std::string PreviewHostTarget();

// 仅复制本次同步 Cook 的值，不延长 Registry 或候选目录的借用。
struct PreviewEvidence
{
    struct Product
    {
        std::string Source;
        ddc::BuildKey Key;
    };
    std::string Fingerprint;
    std::map<asset_tools::ProductId, Product> Products;
};

// 创建与核验共用批次归属检查。核验只打开已存在的目录，不创建工作区或缓存。
[[nodiscard]] ddc::Result<void> BindPreviewWorkspace(const StageRequestIdentity& request, std::string_view batch,
                                                     std::string_view target, const std::filesystem::path& destination,
                                                     const std::filesystem::path* writeDatabase);
[[nodiscard]] ddc::Result<void> WithStageRequest(const std::filesystem::path& path, std::string_view batch,
                                                 const StageRequestSink& accept, CookReport* report,
                                                 PreviewEvidence* preview);
[[nodiscard]] ddc::Result<std::string> EncodePreviewReceipt(const StageReceipt& receipt, const CookReport& report,
                                                            const PreviewEvidence& preview);
[[nodiscard]] int RunPreviewStage(std::span<const std::string_view> args);
} // namespace pg::build
