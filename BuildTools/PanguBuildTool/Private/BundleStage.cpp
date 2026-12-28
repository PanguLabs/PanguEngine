#include "BundleStage.h"

#include "DeploymentManifest.h"
#include "StageBatch.h"
#include "StageDirectory.h"
#include "StageRequest.h"

#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include "AssetFileSystem.h"
#include "PathEncoding.h"
#include <Deployment/FileSource.h>
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio> // IWYU pragma: keep
#include <mach-o/dyld.h>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <sys/fcntl.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h> // IWYU pragma: keep
#endif

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;

[[nodiscard]] ddc::Result<void> CheckBundleRoot(const PreparedBatch& batch, const fs::path& root)
{
    if (batch.Manifest.Layout != deployment::Layout::kBundle || !root.is_absolute() || root == root.root_path() ||
        root.lexically_normal() != root || root.filename().empty())
    {
        return std::unexpected(ddc::Error{
            .Stage = ddc::ErrorStage::kValidate,
            .Path = root,
            .Key = "bundle",
            .Reason = "包操作需要包布局批次和规范的资源绝对路径",
        });
    }
    return {};
}

[[nodiscard]] ddc::Result<void> CheckMembers(const PreparedBatch& batch, const StageDirectory& directory,
                                             bool includeNative = false)
{
    std::vector<std::string_view> paths;
    paths.reserve(batch.Manifest.Members.size());
    for (const auto& member : batch.Manifest.Members)
    {
        if (includeNative || !member.Native)
        {
            paths.emplace_back(member.Path);
        }
    }
    if (auto present = directory.MatchFiles(paths); !present)
    {
        return present;
    }
    for (const auto& member : batch.Manifest.Members)
    {
        if (includeNative || !member.Native)
        {
            if (auto verified = VerifyStageMember(directory.Reader(), member, member.Path); !verified)
            {
                return std::unexpected(std::move(verified.error()));
            }
        }
    }
    return {};
}

[[nodiscard]] std::unexpected<ddc::Error> IosPublicationError(const fs::path& path, std::string reason)
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = path,
        .Key = "iOS App",
        .Reason = std::move(reason),
    });
}

#ifdef __APPLE__
constexpr std::string_view kPublicationRecord = "App.publication";
constexpr std::string_view kLatestReceipt = "LatestReceipt.json";
constexpr std::uint64_t kAppReceiptLimit = std::uint64_t{64} * 1024;

using AppIdentity = deployment::PhysicalFileIdentity;

struct IosOutput
{
    StageDirectory Parent;
    asset_tools::detail::AssetFile Lock;
};

[[nodiscard]] ddc::Result<IosOutput> LockIosOutput(const fs::path& destination)
{
    if (!destination.is_absolute() || destination.lexically_normal() != destination ||
        destination.extension() != ".app" || destination.parent_path().filename() != "Bin")
    {
        return IosPublicationError(destination, "需要规范的 iOS 交付 App 路径");
    }
    auto parent = StageDirectory::Open(destination.parent_path());
    if (!parent)
    {
        return std::unexpected(std::move(parent.error()));
    }
    const auto handle = deployment::BorrowFileDirectory(parent->Reader());
    if (!handle)
    {
        return IosPublicationError(destination, "交付目录缺少固定句柄");
    }
    // 同一消费图中的交付与恢复使用同一把锁，两者不依赖 CMake 进程锁。
    // Darwin SDK 的 openat 在 O_CREAT 模式下以可变参数接收权限。include-cleaner 无法识别部分 SDK 宏。
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg,misc-include-cleaner)
    asset_tools::detail::AssetFile lock{
        openat(*handle, ".pangu-ios-app.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR)};
    // NOLINTEND(cppcoreguidelines-pro-type-vararg,misc-include-cleaner)
    struct stat state{};
    if (lock.Native() < 0 || fstat(lock.Native(), &state) != 0 || !S_ISREG(state.st_mode) || state.st_nlink != 1)
    {
        return IosPublicationError(destination, "无法打开 iOS 交付锁");
    }
    while (flock(lock.Native(), LOCK_EX) != 0)
    {
        if (errno != EINTR)
        {
            return IosPublicationError(destination, "无法取得 iOS 交付锁");
        }
    }
    return IosOutput{.Parent = std::move(*parent), .Lock = std::move(lock)};
}

[[nodiscard]] ddc::Result<std::optional<AppIdentity>> AppAt(const StageDirectory& parent, std::string_view name)
{
    const auto inspected = parent.Inspect(name);
    if (!inspected)
    {
        return std::unexpected(inspected.error());
    }
    if (*inspected == StageMember::kMissing)
    {
        return std::nullopt;
    }
    const auto app = parent.Bind(name);
    if (!app)
    {
        return std::unexpected(app.error());
    }
    return app->Identity().transform([](const AppIdentity& identity) { return std::optional{identity}; });
}

[[nodiscard]] bool StillNamed(const StageDirectory& directory)
{
    const auto held = directory.Identity();
    const auto reopened = StageDirectory::Open(directory.Path());
    if (!held || !reopened)
    {
        return false;
    }
    const auto current = reopened->Identity();
    return current && *current == *held;
}

[[nodiscard]] deployment::Bytes PublicationKey(const AppIdentity& identity, const std::string& name)
{
    const auto bytes = std::as_bytes(std::span{identity});
    const auto fileName = std::as_bytes(std::span{name.c_str(), name.size() + 1});
    deployment::Bytes key(bytes.begin(), bytes.end());
    key.insert(key.end(), fileName.begin(), fileName.end());
    return key;
}

[[nodiscard]] ddc::Result<void> RestoreLatest(const StageDirectory& state, std::string_view batch,
                                              std::span<const std::byte> receipt)
{
    const auto latest = state.Reader().Read(kLatestReceipt, kAppReceiptLimit);
    if (latest && std::ranges::equal(*latest, receipt))
    {
        return {};
    }
    const auto temporary = "LatestReceipt-" + std::string{batch} + ".tmp";
    const auto pending = state.Inspect(temporary);
    if (!pending)
    {
        return std::unexpected(pending.error());
    }
    if (*pending != StageMember::kMissing)
    {
        const auto handle = deployment::BorrowFileDirectory(state.Reader());
        // Darwin SDK 从 unistd.h 间接公开 unlinkat。
        // NOLINTNEXTLINE(misc-include-cleaner)
        if (*pending != StageMember::kFile || !handle || unlinkat(*handle, temporary.c_str(), 0) != 0)
        {
            return IosPublicationError(state.Path(), "无法清理辅助回执的临时文件");
        }
    }
    if (auto written = state.Write(temporary, receipt); !written)
    {
        return written;
    }
    const auto renamed = state.Rename(temporary, kLatestReceipt, StageRenameMode::kReplace);
    if (!renamed)
    {
        return std::unexpected(renamed.error());
    }
    return {};
}

[[nodiscard]] nlohmann::json ParseHandoff(std::span<const std::byte> bytes)
{
    // 已限定长度的本地回执按 UTF-8 字符解析。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    return nlohmann::json::parse(text, nullptr, false);
}

[[nodiscard]] ddc::Result<nlohmann::json> AppHandoff(const StageDirectory& receiptDir, std::string_view batch,
                                                     const fs::path& destination)
{
    std::uint32_t size{};
    if (_NSGetExecutablePath(nullptr, &size) != -1 || size == 0)
    {
        return IosPublicationError(destination, "无法取得 macOS 宿主工具路径");
    }
    std::string executable(size, '\0');
    if (_NSGetExecutablePath(executable.data(), &size) != 0)
    {
        return IosPublicationError(destination, "无法读取 macOS 宿主工具路径");
    }

    std::error_code error;
    const auto tool = fs::canonical(executable.c_str(), error);
    if (error)
    {
        return IosPublicationError(destination, "无法规范化 macOS 宿主工具路径");
    }
    return nlohmann::json{
        {"appRoot", plugin::PathToUtf8(destination, true)},
        {"receipt", plugin::PathToUtf8(receiptDir.Path() / "receipt.json", true)},
        {"batch", batch},
        {"request", plugin::PathToUtf8(receiptDir.Path() / "Request.json", true)},
        {"tool", plugin::PathToUtf8(tool, true)},
    };
}

[[nodiscard]] ddc::Result<std::string> VerifiedHandoff(const StageDirectory& receiptDir, std::string_view batch,
                                                       const fs::path& destination, const fs::path& receiptPath,
                                                       const fs::path& requestPath)
{
    if (receiptPath != receiptDir.Path() / "receipt.json" || requestPath != receiptDir.Path() / "Request.json")
    {
        return IosPublicationError(destination, "iOS 交付需要本轮目录内已核验的回执和请求");
    }
    const auto expected = AppHandoff(receiptDir, batch, destination);
    if (!expected)
    {
        return std::unexpected(expected.error());
    }
    const auto declared = receiptDir.Reader().Read("App.json", kAppReceiptLimit);
    if (!declared || declared->empty())
    {
        return IosPublicationError(destination, "本轮缺少 App 交付回执");
    }
    const auto document = ParseHandoff(*declared);
    if (!document.is_object() || document != *expected)
    {
        return IosPublicationError(destination, "App 交付回执与本轮核验参数不符");
    }
    auto verified = expected->dump() + '\n';
    if (verified.size() > kAppReceiptLimit)
    {
        return IosPublicationError(destination, "App 交付回执超过长度上限");
    }
    return verified;
}
#endif
} // namespace

ddc::Result<void> MaterializeBundle(const PreparedBatch& batch, const fs::path& resourceRoot)
{
    if (auto valid = CheckBundleRoot(batch, resourceRoot); !valid)
    {
        return valid;
    }
    const auto parent = StageDirectory::Open(resourceRoot.parent_path());
    if (!parent)
    {
        return std::unexpected(parent.error());
    }
    const auto name = resourceRoot.filename().generic_u8string();
    const auto directory = parent->Bind(std::string{name.begin(), name.end()}, StageDirectoryMode::kCreateExclusive);
    if (!directory)
    {
        return std::unexpected(directory.error());
    }
    for (const auto& member : batch.Manifest.Members)
    {
        if (member.Native)
        {
            continue;
        }
        auto bytes = ReadStageMember(batch.Payload, member);
        if (!bytes)
        {
            return std::unexpected(std::move(bytes.error()));
        }
        if (auto written = directory->Write(member.Path, *bytes); !written)
        {
            return written;
        }
    }
    return CheckMembers(batch, *directory);
}

ddc::Result<void> VerifyBundle(const PreparedBatch& batch, const fs::path& extractedRoot)
{
    if (auto valid = CheckBundleRoot(batch, extractedRoot); !valid)
    {
        return valid;
    }
    const auto directory = StageDirectory::Open(extractedRoot);
    if (!directory)
    {
        return std::unexpected(directory.error());
    }
    return CheckMembers(batch, *directory);
}

ddc::Result<void> PublishIosBundle(const PreparedBatch& batch, const StageRequestIdentity& request,
                                   const fs::path& destination, const fs::path& receiptPath,
                                   const fs::path& requestPath)
{
#ifdef __APPLE__
    if (auto valid = CheckBundleRoot(batch, destination); !valid)
    {
        return valid;
    }
    if (!request.Identity.Target.starts_with("ios-arm64-") || destination.parent_path() != request.BuildRoot / "Bin" ||
        request.WorkRoot != request.BuildRoot / "Stage")
    {
        return IosPublicationError(destination, "iOS App 的目的目录或候选目录不属于当前构建图");
    }
    const auto output = LockIosOutput(destination);
    const auto source = StageDirectory::Open(request.WorkRoot / "Batches" / batch.Manifest.Batch);
    const auto receiptDir =
        StageDirectory::Open(request.BuildRoot / "Generated/AssetStage/Receipts" / batch.Manifest.Batch);
    if (!output || !source || !receiptDir)
    {
        return IosPublicationError(destination, "无法打开 iOS 的候选、回执或交付目录");
    }
    const auto claimed = receiptDir->Inspect(kPublicationRecord);
    if (!claimed || *claimed != StageMember::kMissing)
    {
        return IosPublicationError(destination, "本轮 iOS 候选已认领或认领记录无效");
    }

    const auto name = destination.filename().string();
    const auto candidate = source->Bind(name);
    const auto previous = AppAt(output->Parent, name);
    if (!candidate || !previous)
    {
        return IosPublicationError(destination, "候选或交付 App 的拼写及物理类型无效");
    }
    const auto identity = candidate->Identity();
    const auto oldParentIdentity = output->Parent.Identity();
    if (!identity || !oldParentIdentity || identity->at(0) != oldParentIdentity->at(0))
    {
        return IosPublicationError(destination, "候选与交付目录必须位于同一卷");
    }
    if (auto verified = CheckMembers(batch, *candidate, true); !verified)
    {
        return verified;
    }
    const auto receipt = VerifiedHandoff(*receiptDir, batch.Manifest.Batch, destination, receiptPath, requestPath);
    if (!receipt)
    {
        return std::unexpected(receipt.error());
    }
    auto journal = PublicationKey(*identity, name);
    const auto receiptBytes = std::as_bytes(std::span{*receipt});
    journal.insert(journal.end(), receiptBytes.begin(), receiptBytes.end());
    // 独占写入并同步候选身份和回执。中断的批次由新一轮构建重做，原候选不再参与交换。
    if (auto claimedNow = receiptDir->Write(kPublicationRecord, journal); !claimedNow)
    {
        return claimedNow;
    }

    const auto sourceHandle = deployment::BorrowFileDirectory(source->Reader());
    const auto targetHandle = deployment::BorrowFileDirectory(output->Parent.Reader());
    const auto currentSource = AppAt(*source, name);
    const auto currentTarget = AppAt(output->Parent, name);
    if (!sourceHandle || !targetHandle || !currentSource || *currentSource != *identity || !currentTarget ||
        *currentTarget != *previous || !StillNamed(*source) || !StillNamed(output->Parent))
    {
        return IosPublicationError(destination, "候选或交付目录在验包后发生变化");
    }
    // 交换成功即完成交付。辅助回执可在同一把锁下依据当前 App 目录身份恢复。
    // Darwin SDK 从 cstdio 间接公开目录交换接口。
    // NOLINTBEGIN(misc-include-cleaner)
    const unsigned int flags = *previous ? RENAME_SWAP : RENAME_EXCL;
    if (renameatx_np(*sourceHandle, name.c_str(), *targetHandle, name.c_str(), flags) != 0)
    // NOLINTEND(misc-include-cleaner)
    {
        const std::error_code error{errno, std::generic_category()};
        return IosPublicationError(destination, "无法原子交付同卷 App: " + error.message());
    }
    return {};
#else
    static_cast<void>(batch);
    static_cast<void>(request);
    static_cast<void>(receiptPath);
    static_cast<void>(requestPath);
    return IosPublicationError(destination, "交付 iOS App 需要 macOS 宿主");
#endif
}

ddc::Result<void> RecoverIosReceipt(const fs::path& destination)
{
#ifdef __APPLE__
    const auto output = LockIosOutput(destination);
    if (!output)
    {
        return std::unexpected(output.error());
    }
    const auto name = destination.filename().string();
    const auto app = AppAt(output->Parent, name);
    const auto state = StageDirectory::Open(destination.parent_path().parent_path() / "Generated/AssetStage");
    if (!app || !*app || !state)
    {
        return IosPublicationError(destination, "无法打开实际 App 或其回执目录");
    }
    const auto receipts = state->Bind("Receipts");
    if (!receipts)
    {
        return std::unexpected(receipts.error());
    }

    const auto identity = PublicationKey(**app, name);
    std::error_code error;
    for (auto entry = fs::directory_iterator(receipts->Path(), error); !error && entry != fs::directory_iterator{};
         entry.increment(error))
    {
        const auto batch = entry->path().filename().string();
        if (!IsStageBatchId(batch))
        {
            continue;
        }
        const auto record = receipts->Bind(batch);
        if (!record)
        {
            continue;
        }
        const auto bytes = record->Reader().Read(kPublicationRecord, kAppReceiptLimit + identity.size());
        if (!bytes || bytes->size() <= identity.size())
        {
            continue;
        }
        const auto data = std::span{*bytes};
        if (std::ranges::equal(data.first(identity.size()), identity))
        {
            const auto expected = AppHandoff(*record, batch, destination);
            if (!expected)
            {
                return std::unexpected(expected.error());
            }
            const auto declared = ParseHandoff(data.subspan(identity.size()));
            if (!declared.is_object() || declared != *expected)
            {
                return IosPublicationError(destination, "当前 App 的交付记录与批次或宿主工具不符");
            }
            const auto current = AppAt(output->Parent, name);
            if (!current || *current != *app || !StillNamed(output->Parent) || !StillNamed(*state))
            {
                return IosPublicationError(destination, "恢复辅助回执时交付目录发生变化");
            }
            const auto verified = expected->dump() + '\n';
            return RestoreLatest(*state, batch, std::as_bytes(std::span{verified}));
        }
    }
    return IosPublicationError(destination, "未找到当前 App 物理身份对应的交付记录");
#else
    return IosPublicationError(destination, "恢复 iOS App 回执需要 macOS 宿主");
#endif
}
} // namespace pg::build
