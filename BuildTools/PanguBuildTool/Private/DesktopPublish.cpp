#include "DesktopPublish.h"

#include "DeploymentManifest.h"
#include "NativeFramework.h"
#include "NativeFrameworkJson.h"
#include "PathEncoding.h"
#include "StageBatch.h"
#include "StageDirectory.h"

#include <AssetBuildTask.h>
#include <AssetCookSession.h>
#include <AssetIdentity.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using namespace deployment;
using Json = nlohmann::json;

constexpr std::string_view kSupportStamp = ".pangu-support";
constexpr std::string_view kVersionStamp = ".pangu-version";
constexpr std::string_view kRawDirectory = "Assets";
constexpr std::string_view kCookLock = ".pangu-cook.lock";

[[nodiscard]] std::unexpected<ddc::Error> Fail(const fs::path& root, std::string reason, std::string key = {})
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = root,
        .Key = std::move(key),
        .Reason = std::move(reason),
    });
}

[[nodiscard]] auto BytesOf(std::string_view value) { return std::as_bytes(std::span{value}); }

[[nodiscard]] std::string SupportStamp(const DeploymentManifest& manifest)
{
    auto members = Json::array();
    for (const auto& member : manifest.Members)
    {
        if (IsSupportCategory(member.Category))
        {
            members.push_back(Json::array({
                member.Path,
                member.Owner,
                std::to_underlying(member.Category),
                member.Length,
                member.Sha256,
                member.Native,
            }));
        }
    }
    if (!manifest.NativeFrameworks.empty())
    {
        members.push_back(NativeFrameworkDocument(manifest.NativeFrameworks));
    }
    const auto encoded = members.dump();
    return manifest.Identity.ProjectId + "/" + manifest.Identity.Target + "/" +
           ddc::HashBytes(BytesOf(encoded)).ToHex();
}

[[nodiscard]] std::string EntrySeal(Entry entry, std::span<const std::byte> support)
{
    entry.Revision = 1;
    const auto encoded = EncodeEntry(entry);
    return encoded ? ddc::HashBytes(*encoded).ToHex() + ddc::HashBytes(support).ToHex() : std::string{};
}

[[nodiscard]] fs::path Utf8Path(std::string_view name) { return fs::path{std::u8string{name.begin(), name.end()}}; }

[[nodiscard]] std::string VersionPath(const Entry& entry) { return entry.Root.substr(0, entry.Root.rfind('/')); }

struct DesktopState
{
    StageDirectory Root;
    std::optional<Entry> Current;
    Bytes Support;
};

[[nodiscard]] ddc::Result<DesktopState> OpenDesktop(const fs::path& path, const Identity& identity)
{
    auto root = StageDirectory::Open(path);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    auto state = DesktopState{.Root = std::move(*root)};
    const auto current = state.Root.Inspect(kEntryName);
    const auto marker = state.Root.Inspect(kSupportStamp);
    if (!current || !marker || *current == StageMember::kDirectory || *marker == StageMember::kDirectory)
    {
        return Fail(path, "部署保留名称存在拼写或用户文件冲突");
    }
    if (*marker == StageMember::kFile)
    {
        // 标记仅存部署身份和支持成员摘要。
        constexpr std::uint64_t kMaxSupportStampBytes = 512;
        const auto support = state.Root.Reader().Read(kSupportStamp, kMaxSupportStampBytes);
        const auto prefix = identity.ProjectId + "/" + identity.Target + "/";
        if (!support || support->size() != prefix.size() + 64 ||
            !std::ranges::equal(std::span{*support}.first(prefix.size()), BytesOf(prefix)))
        {
            return Fail(path, "支持文件标记不属于实际部署身份");
        }
        state.Support = *support;
    }
    if (*current == StageMember::kMissing)
    {
        return state;
    }
    const auto deployment = OpenDeployment(state.Root.Reader(), identity, Layout::kDesktop);
    if (state.Support.empty() || !deployment)
    {
        return Fail(path, "现有入口不属于可验证的桌面部署");
    }
    const auto canonical = EncodeEntry(deployment->Entry);
    const auto bytes = state.Root.Reader().Read(kEntryName, kMaxEntryBytes);
    if (!canonical || !bytes || *canonical != *bytes)
    {
        return Fail(path, "现有入口的字节未匹配发布格式");
    }
    const auto seal = EntrySeal(deployment->Entry, state.Support);
    const auto version = state.Root.Bind(VersionPath(deployment->Entry));
    if (!version)
    {
        return std::unexpected(version.error());
    }
    const auto actual = version->Reader().Read(kVersionStamp, seal.size());
    if (!actual || seal.empty() || !std::ranges::equal(*actual, BytesOf(seal)))
    {
        return Fail(path, "现有入口缺少相同部署身份和目录摘要的版本凭据");
    }
    state.Current = deployment->Entry;
    return state;
}

[[nodiscard]] ddc::Result<bool> SupportTargetExists(const StageDirectory& root, std::string_view member)
{
    auto directory = root;
    while (true)
    {
        const auto slash = member.find('/');
        const auto name = member.substr(0, slash);
        const auto kind = directory.Inspect(name);
        if (!kind)
        {
            return std::unexpected(kind.error());
        }
        if (*kind == StageMember::kMissing || slash == std::string_view::npos)
        {
            return *kind != StageMember::kMissing;
        }
        auto child = directory.Bind(name);
        if (!child)
        {
            return std::unexpected(child.error());
        }
        directory = std::move(*child);
        member.remove_prefix(slash + 1);
    }
}

[[nodiscard]] ddc::Result<void> WriteSupport(const StageDirectory& directory, std::string_view name,
                                             std::span<const std::byte> bytes, bool executable,
                                             const DesktopPublishObserver& observe, DesktopPublishPoint point)
{
    const auto slash = name.rfind('/');
    const auto folder = slash == std::string_view::npos
                            ? ddc::Result<StageDirectory>{directory}
                            : directory.Bind(name.substr(0, slash), StageDirectoryMode::kCreateParents);
    if (!folder)
    {
        return std::unexpected(folder.error());
    }
    const auto basename = name.substr(slash == std::string_view::npos ? 0 : slash + 1);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto seed = std::string{name} + "/" + std::to_string(stamp);
    const auto temporary = std::string{kDesktopSupportTemporaryPrefix} + ddc::HashBytes(BytesOf(seed)).ToHex();
    std::function<bool()> afterPrefix;
    if (observe)
    {
        afterPrefix = [&] { return observe(point).has_value(); };
    }
    if (const auto written = folder->Write(temporary, bytes, executable, afterPrefix); !written)
    {
        return written;
    }
    const auto renamed = folder->Rename(temporary, basename);
    if (!renamed)
    {
        return std::unexpected(renamed.error());
    }
    if (!renamed->Durable)
    {
        return Fail(folder->Path(), "支持文件已提交但目录同步失败", std::string{basename});
    }
    return {};
}

[[nodiscard]] bool IsSupportTemporaryFile(std::string_view name)
{
    if (!name.starts_with(kDesktopSupportTemporaryPrefix))
    {
        return false;
    }
    name.remove_prefix(kDesktopSupportTemporaryPrefix.size());
    return name.size() == 64 &&
           std::ranges::all_of(name, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] bool IsUnpublishedSupportRoot(const StageDirectory& directory)
{
    const auto files = directory.RootFiles();
    return files && std::ranges::contains(*files, kCookLock) &&
           std::ranges::all_of(*files,
                               [](std::string_view name) { return name == kCookLock || IsSupportTemporaryFile(name); });
}

[[nodiscard]] ddc::Result<void> CheckDirectoryIdentity(const StageDirectory& expected, const StageDirectory& actual)
{
    const auto prior = expected.Identity();
    const auto now = actual.Identity();
    if (!prior || !now || *prior != *now)
    {
        return Fail(actual.Path(), "部署目录的物理身份已改变");
    }
    return {};
}

[[nodiscard]] ddc::Result<void> CheckFramework(const StageDirectory& directory, const NativeFrameworkLayout& framework,
                                               std::span<const DeploymentMember> members)
{
    const auto actual = ScanNativeFramework(directory, framework.Path);
    if (!actual)
    {
        return std::unexpected(actual.error());
    }
    auto names = members |
                 std::views::transform([&](const DeploymentMember& member)
                                       { return FrameworkMember(member.Path, framework.Path); }) |
                 std::views::filter([](std::string_view name) { return !name.empty(); });
    if (actual->Layout != framework || !std::ranges::equal(actual->Files, names))
    {
        return Fail(directory.Path(), "已发布原生 Framework 的文件、目录或符号链接与封存清单不符", framework.Path);
    }
    return {};
}

[[nodiscard]] ddc::Result<void> CheckFrameworks(const StageDirectory& directory, const DeploymentManifest& manifest)
{
    for (const auto& framework : manifest.NativeFrameworks)
    {
        const auto root = directory.Bind(framework.Path);
        if (!root)
        {
            return std::unexpected(root.error());
        }
        if (const auto checked = CheckFramework(*root, framework, manifest.Members); !checked)
        {
            return checked;
        }
    }
    return {};
}

[[nodiscard]] ddc::Result<void> InstallFramework(const StageDirectory& directory, const PreparedBatch& batch,
                                                 const NativeFrameworkLayout& framework,
                                                 const DesktopPublishObserver& observe)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto seed = framework.Path + "/" + std::to_string(stamp);
    const auto temporary = std::string{kDesktopSupportTemporaryPrefix} + ddc::HashBytes(BytesOf(seed)).ToHex();
    const auto folder = directory.Bind(temporary, StageDirectoryMode::kCreateExclusive);
    if (!folder)
    {
        return std::unexpected(folder.error());
    }
    for (const auto& member : batch.Manifest.Members)
    {
        const auto relative = FrameworkMember(member.Path, framework.Path);
        if (relative.empty())
        {
            continue;
        }
        const auto bytes = ReadStageMember(batch.Payload, member);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        const auto executable = std::ranges::binary_search(framework.Executables, relative);
        if (const auto written =
                WriteSupport(*folder, relative, *bytes, executable, observe, DesktopPublishPoint::kWriteSupportFile);
            !written)
        {
            return written;
        }
    }
    if (const auto layout = InstallNativeFrameworkLayout(*folder, framework); !layout)
    {
        return layout;
    }
    if (const auto checked = CheckFramework(*folder, framework, batch.Manifest.Members); !checked)
    {
        return checked;
    }
    const auto current = directory.Bind(temporary);
    if (!current)
    {
        return std::unexpected(current.error());
    }
    if (const auto same = CheckDirectoryIdentity(*folder, *current); !same)
    {
        return same;
    }
    const auto renamed = directory.MoveTo(temporary, directory, framework.Path, StageMember::kDirectory);
    if (!renamed || !renamed->Durable)
    {
        return Fail(directory.Path(), "无法独占提交原生 Framework 或同步部署根", framework.Path);
    }
    return {};
}

[[nodiscard]] ddc::Result<void> InstallSupport(DesktopState& state, const PreparedBatch& batch, std::string_view stamp,
                                               const DesktopPublishObserver& observe)
{
    const bool owned = !state.Support.empty();
    if (!owned)
    {
        const auto versions = state.Root.Inspect("Versions");
        if (!versions || *versions != StageMember::kMissing)
        {
            return Fail(state.Root.Path(), "新部署的 Versions 与已有目录冲突");
        }
    }
    std::vector<const NativeFrameworkLayout*> missingFrameworks;
    for (const auto& framework : batch.Manifest.NativeFrameworks)
    {
        const auto kind = state.Root.Inspect(framework.Path);
        if (!kind)
        {
            return std::unexpected(kind.error());
        }
        if (*kind == StageMember::kMissing && !state.Current)
        {
            missingFrameworks.push_back(&framework);
            continue;
        }
        if (!owned || *kind != StageMember::kDirectory)
        {
            return Fail(state.Root.Path(), "原生 Framework 缺失或与既有用户文件冲突", framework.Path);
        }
        const auto root = state.Root.Bind(framework.Path);
        if (!root)
        {
            return std::unexpected(root.error());
        }
        if (const auto checked = CheckFramework(*root, framework, batch.Manifest.Members); !checked)
        {
            return checked;
        }
    }
    for (const auto& member : batch.Manifest.Members)
    {
        if (!IsSupportCategory(member.Category))
        {
            continue;
        }
        const auto exists = SupportTargetExists(state.Root, member.Path);
        if (!exists)
        {
            return std::unexpected(exists.error());
        }
        if (*exists && !owned)
        {
            return Fail(state.Root.Path(), "新部署的支持文件与用户文件冲突", member.Path);
        }
        if (*exists || state.Current)
        {
            if (auto verified = ReadStageMember(state.Root.Reader(), member); !verified)
            {
                return std::unexpected(std::move(verified.error()));
            }
        }
    }
    if (state.Current)
    {
        return {};
    }
    if (!owned)
    {
        // 先独占标记本次预检通过的支持文件集合，便于进程中断后续拷。
        if (const auto written = WriteSupport(state.Root, kSupportStamp, BytesOf(stamp), false, observe,
                                              DesktopPublishPoint::kWriteSupportMarker);
            !written)
        {
            return written;
        }
        state.Support.assign(BytesOf(stamp).begin(), BytesOf(stamp).end());
    }
    for (const auto* framework : missingFrameworks)
    {
        if (const auto installed = InstallFramework(state.Root, batch, *framework, observe); !installed)
        {
            return installed;
        }
    }
    for (const auto& member : batch.Manifest.Members)
    {
        if (!IsSupportCategory(member.Category) ||
            FindNativeFramework(batch.Manifest.NativeFrameworks, member.Path) != nullptr)
        {
            continue;
        }
        const auto exists = SupportTargetExists(state.Root, member.Path);
        if (!exists)
        {
            return std::unexpected(exists.error());
        }
        if (*exists)
        {
            continue;
        }
        const auto bytes = ReadStageMember(batch.Payload, member);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        if (auto written = WriteSupport(state.Root, member.Path, *bytes, member.Category == MemberCategory::kBinary,
                                        observe, DesktopPublishPoint::kWriteSupportFile);
            !written)
        {
            return written;
        }
    }
    return {};
}

[[nodiscard]] ddc::Result<DesktopState> ChooseRoot(asset_tools::CookSession& session, const PreparedBatch& batch,
                                                   std::string_view stamp)
{
    auto state = OpenDesktop(session.Destination(), batch.Manifest.Identity);
    if (!state || state->Support.empty() || std::ranges::equal(state->Support, BytesOf(stamp)))
    {
        return state;
    }
    const auto base = state->Root.Path();
    const auto suffix = ddc::HashBytes(BytesOf(stamp)).ToHex();
    constexpr std::size_t kSuffixLength = 16;
    const auto name = plugin::PathToUtf8(base.filename(), true) + ".pangu-" + suffix.substr(0, kSuffixLength);
    const auto parent = StageDirectory::Open(base.parent_path());
    if (!parent)
    {
        return std::unexpected(parent.error());
    }
    const auto exists = parent->Inspect(name);
    if (!exists)
    {
        return std::unexpected(exists.error());
    }
    const auto alternate = parent->Bind(name, *exists == StageMember::kMissing ? StageDirectoryMode::kCreateExclusive
                                                                               : StageDirectoryMode::kExisting);
    if (!alternate)
    {
        return std::unexpected(alternate.error());
    }
    if (const auto locked = session.LockPublicationDestination(alternate->Path()); !locked)
    {
        return Fail(alternate->Path(), locked.error().Reason, locked.error().Location);
    }
    if (session.Destination() != alternate->Path())
    {
        return Fail(alternate->Path(), "独立部署目录的实际根已改变");
    }
    auto separate = OpenDesktop(alternate->Path(), batch.Manifest.Identity);
    if (!separate)
    {
        return separate;
    }
    if (const auto same = CheckDirectoryIdentity(*alternate, separate->Root); !same)
    {
        return std::unexpected(same.error());
    }
    if ((!separate->Support.empty() && !std::ranges::equal(separate->Support, BytesOf(stamp))) ||
        (separate->Support.empty() && !IsUnpublishedSupportRoot(separate->Root)))
    {
        return Fail(alternate->Path(), "独立部署目录已有不同归属的文件");
    }
    return separate;
}

[[nodiscard]] ddc::Result<StageDirectory> BindVerifiedVersion(const DesktopState& state, const StageDirectory& prior,
                                                              std::string_view relative)
{
    auto version = state.Root.Bind(relative);
    if (!version)
    {
        return version;
    }
    if (const auto same = CheckDirectoryIdentity(prior, *version); !same)
    {
        return std::unexpected(same.error());
    }
    return version;
}

struct VerifiedMember
{
    std::string_view Path;
    PhysicalFileStamp Stamp;
    bool Support{};
};

struct VerifiedTarget
{
    std::vector<std::string_view> VersionFiles;
    std::vector<VerifiedMember> Members;
};

[[nodiscard]] ddc::Result<VerifiedTarget> VerifyTarget(const DesktopState& state, const StageDirectory& prior,
                                                       const PreparedBatch& batch,
                                                       const DesktopPublishObserver& observe)
{
    const auto path = VersionPath(batch.Entry);
    const auto version = BindVerifiedVersion(state, prior, path);
    if (!version)
    {
        return std::unexpected(version.error());
    }
    const auto prefix = path + "/";
    auto result = VerifiedTarget{.VersionFiles = {kVersionStamp}};
    result.Members.reserve(batch.Manifest.Members.size() + 1);
    auto observeFirstMember = static_cast<bool>(observe);
    for (const auto& member : batch.Manifest.Members)
    {
        auto relative = std::string_view{member.Path};
        const auto support = IsSupportCategory(member.Category);
        if (!support)
        {
            if (!relative.starts_with(prefix))
            {
                return Fail(version->Path(), "资产成员未限定在已分配版本内", member.Path);
            }
            relative.remove_prefix(prefix.size());
            result.VersionFiles.push_back(relative);
        }
        const auto& source = support ? state.Root.Reader() : version->Reader();
        const auto stamp = VerifyStageMember(source, member, relative);
        if (!stamp)
        {
            return std::unexpected(stamp.error());
        }
        result.Members.push_back({.Path = relative, .Stamp = *stamp, .Support = support});
        if (std::exchange(observeFirstMember, false))
        {
            if (auto checked = observe(DesktopPublishPoint::kVerifyTarget); !checked)
            {
                return std::unexpected(std::move(checked.error()));
            }
        }
    }
    const auto seal = EntrySeal(batch.Entry, state.Support);
    const auto actual = version->Reader().ReadStampedFile(kVersionStamp, seal.size());
    if (!actual || seal.empty() || !std::ranges::equal(actual->Content, BytesOf(seal)))
    {
        return Fail(version->Path(), "版本凭据未匹配已验证入口与支持文件");
    }
    result.Members.push_back({.Path = kVersionStamp, .Stamp = actual->Stamp});
    if (const auto matched = version->MatchFiles(result.VersionFiles, std::array{kRawDirectory}); !matched)
    {
        return std::unexpected(matched.error());
    }
    if (const auto checked = CheckFrameworks(state.Root, batch.Manifest); !checked)
    {
        return std::unexpected(checked.error());
    }
    return result;
}

[[nodiscard]] ddc::Result<void> RecheckTarget(const StageDirectory& root, const StageDirectory& version,
                                              const VerifiedTarget& target, const DeploymentManifest& manifest)
{
    for (const auto& member : target.Members)
    {
        const auto& directory = member.Support ? root : version;
        const auto current = directory.Reader().ReadFileStamp(member.Path);
        if (!current || *current != member.Stamp)
        {
            return Fail(directory.Path(), "目标成员在核对后发生变化", std::string{member.Path});
        }
    }
    if (const auto checked = CheckFrameworks(root, manifest); !checked)
    {
        return checked;
    }
    return version.MatchFiles(target.VersionFiles, std::array{kRawDirectory});
}

[[nodiscard]] ddc::Result<void> CopyVersion(const StageDirectory& version, const DesktopState& state,
                                            const PreparedBatch& batch, const DesktopPublishObserver& observe)
{
    if (observe)
    {
        if (auto checked = observe(DesktopPublishPoint::kCopy); !checked)
        {
            return checked;
        }
    }
    if (const auto raw = version.Bind(kRawDirectory, StageDirectoryMode::kCreateExclusive); !raw)
    {
        return std::unexpected(raw.error());
    }
    const auto prefix = VersionPath(batch.Entry) + "/";
    for (const auto& member : batch.Manifest.Members)
    {
        if (IsSupportCategory(member.Category))
        {
            continue;
        }
        const auto bytes = ReadStageMember(batch.Payload, member);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        if (!member.Path.starts_with(prefix))
        {
            return Fail(version.Path(), "资产不属于本轮版本", member.Path);
        }
        if (const auto written = version.Write(std::string_view{member.Path}.substr(prefix.size()), *bytes); !written)
        {
            return written;
        }
    }
    const auto seal = EntrySeal(batch.Entry, state.Support);
    return version.Write(kVersionStamp, BytesOf(seal));
}

[[nodiscard]] ddc::Result<PublishResult> SwitchEntry(asset_tools::CookSession& session, const DesktopState& state,
                                                     const StageDirectory& version, const PreparedBatch& batch,
                                                     const DesktopPublishObserver& observe,
                                                     const std::function<ddc::Result<void>()>& revalidate)
{
    auto entry = batch.Entry;
    const auto previous = state.Current ? state.Current->Revision.value_or(0) : 0;
    if (previous == std::numeric_limits<std::uint64_t>::max())
    {
        return Fail(state.Root.Path(), "桌面发布修订号耗尽");
    }
    entry.Revision = previous + 1;
    const auto encoded = EncodeEntry(entry);
    if (!encoded)
    {
        return Fail(state.Root.Path(), "无法编码已验证版本的入口");
    }
    if (observe)
    {
        if (auto checked = observe(DesktopPublishPoint::kSynchronize); !checked)
        {
            return std::unexpected(std::move(checked.error()));
        }
    }
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temporary = ".pangu-current-" + batch.Manifest.Batch + "-" + std::to_string(stamp);
    if (const auto written = state.Root.Write(temporary, *encoded); !written)
    {
        return std::unexpected(written.error());
    }
    if (observe)
    {
        if (auto checked = observe(DesktopPublishPoint::kReplaceEntry); !checked)
        {
            return std::unexpected(std::move(checked.error()));
        }
    }
    const auto current = OpenDesktop(state.Root.Path(), batch.Manifest.Identity);
    const auto expected = state.Current ? EncodeEntry(*state.Current) : Checked<Bytes>{Bytes{}};
    const auto actual = current && current->Current ? EncodeEntry(*current->Current) : Checked<Bytes>{Bytes{}};
    if (!current || !expected || !actual || *expected != *actual || current->Support != state.Support)
    {
        return Fail(state.Root.Path(), "提交期间入口或支持文件标记发生变化");
    }
    if (const auto same = CheckDirectoryIdentity(state.Root, current->Root); !same)
    {
        return std::unexpected(same.error());
    }
    const auto target = VerifyTarget(state, version, batch, observe);
    if (!target)
    {
        return std::unexpected(target.error());
    }
    // 目标载荷的全量读取结束后复核作者输入，缩短复核与提交之间的窗口。
    if (const auto verified = revalidate(); !verified)
    {
        return std::unexpected(verified.error());
    }
    const auto latest = StageDirectory::Open(state.Root.Path());
    if (!latest)
    {
        return std::unexpected(latest.error());
    }
    if (const auto same = CheckDirectoryIdentity(state.Root, *latest); !same)
    {
        return std::unexpected(same.error());
    }
    const auto live = state.Current ? latest->Reader().Read(kEntryName, expected->size()) : Checked<Bytes>{Bytes{}};
    const auto support = latest->Reader().Read(kSupportStamp, state.Support.size());
    const auto staged = latest->Reader().Read(temporary, encoded->size());
    if (!live || *live != *expected || !support || *support != state.Support || !staged || *staged != *encoded)
    {
        return Fail(state.Root.Path(), "提交期间入口、支持文件标记或临时入口发生变化");
    }
    if (const auto checked = RecheckTarget(*latest, version, *target, batch.Manifest); !checked)
    {
        return std::unexpected(checked.error());
    }
    const auto entryStatus = latest->Inspect(kEntryName);
    if (!entryStatus)
    {
        return std::unexpected(entryStatus.error());
    }
    if (*entryStatus != (state.Current ? StageMember::kFile : StageMember::kMissing))
    {
        return Fail(latest->Path(), "提交期间入口存在状态发生变化", std::string{kEntryName});
    }
    // 成员核对后再确认入口即将引用的仍是原目录。
    const auto bound = BindVerifiedVersion(state, version, VersionPath(batch.Entry));
    if (!bound)
    {
        return std::unexpected(bound.error());
    }
    const auto renamed = state.Root.Rename(temporary, kEntryName,
                                           state.Current ? StageRenameMode::kReplace : StageRenameMode::kExclusive);
    if (!renamed)
    {
        return std::unexpected(renamed.error());
    }
    auto result = PublishResult{.Revision = *entry.Revision, .VersionRoot = version.Path()};
    if (!renamed->Durable)
    {
        result.StateWarning = "入口已切换，入口目录持久化待核对";
    }
    const auto recorded = [&] -> asset_tools::Result<void>
    {
        if (observe)
        {
            if (const auto checked = observe(DesktopPublishPoint::kRecordPublication); !checked)
            {
                return std::unexpected(asset_tools::AssetIssue{.Reason = checked.error().Reason});
            }
        }
        return session.RecordPublication(
            {.CatalogHash = batch.Manifest.CatalogSetHash, .InputManifestHash = batch.Manifest.InputManifestHash});
    }();
    if (!recorded)
    {
        if (!result.StateWarning.empty())
        {
            result.StateWarning += "。";
        }
        result.StateWarning += "入口已提交，发布记录写入失败：" + recorded.error().Reason;
    }
    return result;
}

[[nodiscard]] ddc::Result<void> ValidateBatch(const PreparedBatch& batch)
{
    if (batch.Manifest.Layout != Layout::kDesktop || !IsReleaseSegment(batch.Manifest.Batch) ||
        batch.Entry.Root != StageCompiledRoot(Layout::kDesktop, batch.Manifest.Batch))
    {
        return Fail(batch.PayloadRoot, "发布需要本轮桌面布局与版本根");
    }
    return VerifyPreparedBatch(batch);
}

[[nodiscard]] ddc::Result<PublishResult> Publish(const StageView& view, const PreparedBatch& batch,
                                                 const StageRequest* request, const DesktopPublishObserver& observe)
{
    if (const auto valid = ValidateBatch(batch); !valid)
    {
        return std::unexpected(valid.error());
    }
    const auto stamp = SupportStamp(batch.Manifest);
    auto state = ChooseRoot(view.Session, batch, stamp);
    if (!state)
    {
        return std::unexpected(state.error());
    }
    const auto path = VersionPath(batch.Entry);
    const auto versions = state->Root.Inspect("Versions");
    if (!versions || *versions == StageMember::kFile)
    {
        return Fail(state->Root.Path(), "版本目录与已有用户文件冲突");
    }
    if (*versions == StageMember::kDirectory)
    {
        const auto parent = state->Root.Bind("Versions");
        const auto reserved =
            parent ? parent->Inspect(batch.Manifest.Batch) : ddc::Result<StageMember>{std::unexpected(parent.error())};
        if (!reserved || *reserved != StageMember::kMissing)
        {
            return Fail(state->Root.Path(), "本轮版本名称已存在", batch.Manifest.Batch);
        }
    }
    if (const auto installed = InstallSupport(*state, batch, stamp, observe); !installed)
    {
        return std::unexpected(installed.error());
    }
    const auto version = state->Root.Bind(path, StageDirectoryMode::kCreateExclusive);
    if (!version)
    {
        return std::unexpected(version.error());
    }
    if (const auto copied = CopyVersion(*version, *state, batch, observe); !copied)
    {
        return std::unexpected(copied.error());
    }
    return SwitchEntry(
        view.Session, *state, *version, batch, observe,
        [&] -> ddc::Result<void>
        {
            if (const auto verified = VerifyPreparedBatch(batch); !verified)
            {
                return verified;
            }
            if (observe)
            {
                if (auto checked = observe(DesktopPublishPoint::kRevalidateInputs); !checked)
                {
                    return checked;
                }
            }
            return RevalidateStageInputs(
                view, batch, request,
                [&] { return observe ? observe(DesktopPublishPoint::kReopenFrameworkSources) : ddc::Result<void>{}; });
        });
}
} // namespace

ddc::Result<PublishResult> PublishDesktop(const StageView& view, const PreparedBatch& batch)
{
    return Publish(view, batch, nullptr, {});
}

ddc::Result<PublishResult> PublishDesktop(const StageView& view, const PreparedBatch& batch,
                                          const StageRequest& request, const DesktopPublishObserver& observe)
{
    return Publish(view, batch, &request, observe);
}

ddc::Result<PublishResult> SelectDesktopVersion(asset_tools::CookSession& session, const PreparedBatch& batch)
{
    if (const auto valid = ValidateBatch(batch); !valid)
    {
        return std::unexpected(valid.error());
    }
    const auto state = OpenDesktop(session.Destination(), batch.Manifest.Identity);
    if (!state || !state->Current || !std::ranges::equal(state->Support, BytesOf(SupportStamp(batch.Manifest))))
    {
        return Fail(session.Destination(), "保留版本不属于当前桌面部署");
    }
    const auto version = state->Root.Bind(VersionPath(batch.Entry));
    if (!version)
    {
        return std::unexpected(version.error());
    }
    return SwitchEntry(session, *state, *version, batch, {}, [&] { return VerifyPreparedBatch(batch); });
}
} // namespace pg::build
