#pragma once

#include "BuiltinCook.h"
#include "DeploymentManifest.h"
#include "NativeFramework.h"

#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <WindowTypes.h>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build
{
inline constexpr std::string_view kDesktopSupportTemporaryPrefix = ".pangu-support-tmp-";

struct SupportFile
{
    std::filesystem::path Source;
    std::string Owner;
    MemberCategory Category{MemberCategory::kConfig};
    // 相对于 Payload 根。Native 标记由原生打包器安排最终位置的文件。
    std::string Path;
    bool Native{};
};

struct StageRequest
{
    BuiltinCookRequest Cook;
    deployment::Identity Identity;
    std::string Batch;
    deployment::Layout Layout{deployment::Layout::kDesktop};
    asset_tools::CookMode Strategy{asset_tools::CookMode::kDevelopment};
    std::filesystem::path WorkRoot;
    std::vector<std::string> ExportedTags;
    window::Settings Window;
    std::optional<deployment::RenderDefaults> RenderDefaults;
    std::vector<SupportFile> SupportFiles;
    std::vector<NativeFrameworkSource> NativeFrameworks;
};

struct StageReceipt
{
    deployment::Identity Identity;
    std::string Batch;
    std::filesystem::path ManifestPath;
    ddc::ContentHash ManifestHash;
    std::filesystem::path DesktopRoot;
    std::optional<std::uint64_t> Revision;
    std::string StateWarning;
};

struct PreparedBatch
{
    DeploymentManifest Manifest;
    ddc::ContentHash ManifestHash;
    deployment::Entry Entry;
    std::filesystem::path PayloadRoot;
    deployment::Source Payload;
    deployment::Source Evidence;
    deployment::DeploymentView Deployment;
};

[[nodiscard]] ddc::Result<StageReceipt> PrepareBatch(const StageView& view, const StageRequest& request);
[[nodiscard]] ddc::Result<PreparedBatch> OpenBatch(const StageReceipt& receipt, const deployment::Identity& identity,
                                                   std::string_view expectedBatch);
[[nodiscard]] ddc::Result<void> VerifyPreparedBatch(const PreparedBatch& batch);
[[nodiscard]] ddc::Result<void> RevalidateStageInputs(const StageView& view, const PreparedBatch& batch,
                                                      const StageRequest* request,
                                                      const std::function<ddc::Result<void>()>& beforeFrameworkReopen);
[[nodiscard]] ddc::Result<deployment::Bytes> ReadStageMember(const deployment::Source& source,
                                                             const DeploymentMember& member);
[[nodiscard]] ddc::Result<deployment::PhysicalFileStamp>
VerifyStageMember(const deployment::Source& source, const DeploymentMember& member, std::string_view relativePath);
} // namespace pg::build
