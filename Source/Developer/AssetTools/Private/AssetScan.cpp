#include <AssetScan.h>

#include "AssetFileSystem.h"

#include <AssetIdentity.h>
#include <AssetPath.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace pg::asset_tools
{
std::optional<FileRole> ClassifyAssetFile(std::string_view foldedKey)
{
    if (foldedKey.ends_with(".meta"))
    {
        return FileRole::kSidecar;
    }
    if (foldedKey.ends_with(".gltf") || foldedKey.ends_with(".png"))
    {
        return FileRole::kExternalSource;
    }
    constexpr std::array<std::string_view, 5> kNativeSuffixes{
        ".scene", ".prefab", ".input", ".material", ".importpreset",
    };
    if (std::ranges::any_of(kNativeSuffixes, [foldedKey](auto suffix) { return foldedKey.ends_with(suffix); }))
    {
        return FileRole::kNativeSource;
    }
    if (foldedKey.ends_with(".schema"))
    {
        return FileRole::kAuxiliary;
    }
    return std::nullopt;
}

namespace
{
namespace fs = std::filesystem;

constexpr std::uint64_t kDigestOffset = 14695981039346656037ULL;
constexpr std::uint64_t kDigestPrime = 1099511628211ULL;

struct FileContent
{
    detail::PhysicalIdentity Identity;
    std::uint64_t Length{};
    std::uint64_t Digest{kDigestOffset};
    fs::path ResolvedPath{};
};

[[nodiscard]] std::expected<FileContent, std::error_code>
ReadContent(const detail::AssetFile& file, std::string* bytes,
            std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max())
{
    const auto identity = file.Identity();
    if (!identity)
    {
        return std::unexpected(identity.error());
    }
    FileContent content{.Identity = *identity};
    constexpr std::size_t kReadSize = 64UZ * 1024UZ;
    std::array<char, kReadSize> buffer{};
    // 扫描始终读取全部字节，解码时才保留这些字节。
    auto read = file.Read(buffer);
    while (read && *read != 0)
    {
        const auto chunk = std::string_view(buffer.data(), *read);
        if (chunk.size() > maxBytes - content.Length)
        {
            return std::unexpected(std::make_error_code(std::errc::file_too_large));
        }
        content.Length += chunk.size();
        for (const auto byte : chunk)
        {
            content.Digest = (content.Digest ^ static_cast<unsigned char>(byte)) * kDigestPrime;
        }
        if (bytes != nullptr)
        {
            bytes->append(chunk);
        }
        read = file.Read(buffer);
    }
    if (!read)
    {
        return std::unexpected(read.error());
    }
    return content;
}

[[nodiscard]] std::string LogicalKey(std::string_view prefix, const fs::path& relative)
{
    return std::string(prefix) + "/" + AssetPathUtf8(fs::path(FoldAssetPath(relative)));
}

[[nodiscard]] AssetIssue Issue(AssetIssueCategory category, std::string_view key, std::string_view location,
                               std::string_view reason)
{
    return AssetIssue{
        .Category = category,
        .Key = std::string(key),
        .Location = std::string(location),
        .RelatedIdentity = {},
        .Reason = std::string(reason),
    };
}

struct DiscoveredEntry
{
    FileRecord Record;
    // 无法读取的候选和目录仍占用逻辑键。
    bool AffectsDiscovery{};
};

struct Discovery
{
    std::vector<DiscoveredEntry> Entries;
    ScanResult Result;

    void Report(AssetIssue issue)
    {
        Result.Complete = false;
        Result.Issues.push_back(std::move(issue));
    }
};

struct DirectoryCursor
{
    detail::Directory Folder;
    fs::path Relative;
    std::vector<detail::DiskEntry> Entries;
    std::size_t Next{};
};

struct MountedRoot
{
    fs::path Path;
    detail::Directory Folder;
};

void OpenDirectory(Discovery& discovery, const AssetMount& mount, detail::Directory physical, const fs::path& relative,
                   std::vector<DirectoryCursor>& active)
{
    auto listing = detail::ListDirectory(*physical);
    if (listing.Error)
    {
        const auto key = relative.empty() ? mount.VirtualPrefix : LogicalKey(mount.VirtualPrefix, relative);
        discovery.Report(Issue(AssetIssueCategory::kUnreadable, key, AssetPathUtf8(relative), listing.Error.message()));
    }
    active.push_back({.Folder = std::move(physical), .Relative = relative, .Entries = std::move(listing.Entries)});
}

void DiscoverEntry(Discovery& discovery, const AssetMount& mount, const MountedRoot& root,
                   const detail::DiskEntry& disk, std::vector<DirectoryCursor>& active)
{
    using detail::EntryKind;
    const auto& parent = active.back();
    const auto relative = parent.Relative / disk.Name;
    const bool ordinary = disk.Kind == EntryKind::kFile || disk.Kind == EntryKind::kOther;
    if (!HasPortableAssetPath(disk.Name))
    {
        const auto display = TryAssetPathUtf8(disk.Name);
#ifdef _WIN32
        const bool unsupported = display && !ClassifyAssetFile(asset::detail::FoldName(*display));
#else
        // POSIX 原生文件名可能不是 UTF-8，ASCII 后缀仍可直接比较。
        const bool unsupported = !ClassifyAssetFile(asset::detail::FoldName(disk.Name.native()));
#endif
        if (ordinary && unsupported)
        {
            return;
        }
        discovery.Report(Issue(AssetIssueCategory::kInvalidPath, mount.VirtualPrefix,
                               AssetPathUtf8(display ? relative : parent.Relative), "目录项名称不可移植"));
        return;
    }
    const auto key = LogicalKey(mount.VirtualPrefix, relative);
    const auto location = AssetPathUtf8(relative);
    const auto role = ClassifyAssetFile(key);
    auto& entry = discovery.Entries.emplace_back(DiscoveredEntry{
        .Record =
            {
                .MountPrefix = mount.VirtualPrefix,
                .Root = root.Path,
                .OriginalPath = relative,
                .Key = key,
                .Role = role.value_or(FileRole::kAuxiliary),
                .PairedKey = {},
                .RootIdentity = root.Folder->Identity,
            },
        .AffectsDiscovery = role.has_value() || disk.Kind == EntryKind::kDirectory,
    });
    if (!role && ordinary)
    {
        return;
    }
    const auto physical =
        detail::ResolveEntry(root.Folder, parent.Folder, root.Path, disk.Name, key, location, role.has_value());
    if (!physical)
    {
        discovery.Report(physical.error());
        return;
    }
    if (physical->Kind == EntryKind::kDirectory)
    {
        entry.AffectsDiscovery = true;
        const auto ancestor = std::ranges::any_of(active, [&](const auto& cursor)
                                                  { return cursor.Folder->Identity == physical->Folder->Identity; });
        if (ancestor)
        {
            discovery.Report(Issue(AssetIssueCategory::kDirectoryCycle, key, location, "目录链接指向祖先"));
            return;
        }
        OpenDirectory(discovery, mount, physical->Folder, relative, active);
        return;
    }
    if (!role)
    {
        return;
    }
    if (physical->Kind != EntryKind::kFile)
    {
        discovery.Report(Issue(AssetIssueCategory::kUnreadable, key, location, "非常规文件"));
        return;
    }
    const auto content = ReadContent(physical->File, nullptr);
    if (!content)
    {
        discovery.Report(Issue(AssetIssueCategory::kUnreadable, key, location, content.error().message()));
        return;
    }
    entry.Record.Length = content->Length;
    entry.Record.Digest = content->Digest;
    entry.Record.PhysicalIdentity = content->Identity;
    entry.Record.ResolvedPath = physical->Relative;
}

void DiscoverMount(Discovery& discovery, const AssetMount& mount, const MountedRoot& root)
{
    std::vector<DirectoryCursor> active;
    OpenDirectory(discovery, mount, root.Folder, {}, active);
    while (!active.empty())
    {
        auto& directory = active.back();
        if (directory.Next == directory.Entries.size())
        {
            active.pop_back();
            continue;
        }
        DiscoverEntry(discovery, mount, root, directory.Entries.at(directory.Next++), active);
    }
}

[[nodiscard]] bool IsUnderConflict(const std::set<std::string>& conflicts, std::string_view key)
{
    if (conflicts.contains(std::string(key)))
    {
        return true;
    }
    for (auto slash = key.rfind('/'); slash != std::string_view::npos && slash != 0; slash = key.rfind('/'))
    {
        key = key.substr(0, slash);
        if (conflicts.contains(std::string(key)))
        {
            return true;
        }
    }
    return false;
}

void ResolveConflicts(Discovery& discovery)
{
    auto& entries = discovery.Entries;
    std::ranges::sort(entries,
                      [](const DiscoveredEntry& left, const DiscoveredEntry& right)
                      {
                          return std::tie(left.Record.MountPrefix, left.Record.Key, left.Record.OriginalPath) <
                                 std::tie(right.Record.MountPrefix, right.Record.Key, right.Record.OriginalPath);
                      });
    std::map<detail::PhysicalIdentity, const FileRecord*> physicalFiles;
    std::map<std::string_view, const DiscoveredEntry*> logicalEntries;
    std::set<std::string> conflicts;

    const auto conflict = [&](AssetIssueCategory category, const FileRecord& current, const FileRecord& prior)
    {
        const auto reason = "与 " + prior.Key + " (" + AssetPathUtf8(prior.OriginalPath) + ") 冲突";
        discovery.Report(Issue(category, current.Key, AssetPathUtf8(current.OriginalPath), reason));
        conflicts.insert(current.Key);
        conflicts.insert(prior.Key);
    };
    for (const auto& entry : entries)
    {
        const auto& record = entry.Record;
        const auto [logical, newKey] = logicalEntries.try_emplace(record.Key, &entry);
        if (!newKey && (entry.AffectsDiscovery || logical->second->AffectsDiscovery))
        {
            conflict(AssetIssueCategory::kPathCollision, record, logical->second->Record);
        }
        if (record.PhysicalIdentity)
        {
            const auto [physical, newIdentity] = physicalFiles.try_emplace(*record.PhysicalIdentity, &record);
            if (!newIdentity)
            {
                conflict(AssetIssueCategory::kPhysicalAlias, record, *physical->second);
            }
        }
    }
    discovery.Result.Members.reserve(entries.size());
    for (const auto& entry : entries)
    {
        discovery.Result.Members.push_back({.Key = entry.Record.Key, .Relative = entry.Record.OriginalPath});
    }
    for (auto& entry : entries)
    {
        if (entry.Record.PhysicalIdentity && !IsUnderConflict(conflicts, entry.Record.Key))
        {
            discovery.Result.Files.push_back(std::move(entry.Record));
        }
    }
}

void PairSidecars(ScanResult& result)
{
    std::map<std::string_view, FileRecord*> sources;
    std::map<std::string_view, FileRecord*> sidecars;
    constexpr std::string_view kMetaSuffix = ".meta";
    for (auto& file : result.Files)
    {
        if (file.Role == FileRole::kExternalSource)
        {
            sources.try_emplace(file.Key, &file);
        }
        if (file.Role == FileRole::kSidecar)
        {
            sidecars.try_emplace(std::string_view(file.Key).substr(0, file.Key.size() - kMetaSuffix.size()), &file);
        }
    }
    for (const auto& [key, source] : sources)
    {
        if (const auto sidecar = sidecars.find(key); sidecar != sidecars.end())
        {
            source->PairedKey = sidecar->second->Key;
            sidecar->second->PairedKey = key;
        }
        else
        {
            result.Issues.push_back(Issue(AssetIssueCategory::kMissingSidecar, key, AssetPathUtf8(source->OriginalPath),
                                          "缺少同目录伴随文件"));
        }
    }
    for (const auto& [key, sidecar] : sidecars)
    {
        if (!sources.contains(key))
        {
            result.Issues.push_back(Issue(AssetIssueCategory::kOrphanSidecar, sidecar->Key,
                                          AssetPathUtf8(sidecar->OriginalPath), "伴随文件没有对应源文件"));
        }
    }
}

[[nodiscard]] std::optional<std::string> FoldMountPrefix(std::string_view prefix)
{
    if (!prefix.starts_with('/') || !asset::detail::IsValidUtf8(prefix))
    {
        return std::nullopt;
    }
    const fs::path path(std::u8string(prefix.begin() + 1, prefix.end()));
    if (!HasPortableAssetPath(path) || path == "." || AssetPathUtf8(path) != prefix.substr(1) ||
        path.lexically_normal() != path)
    {
        return std::nullopt;
    }
    return AssetPathUtf8(fs::path(FoldAssetPath(path)));
}

[[nodiscard]] std::expected<MountedRoot, AssetIssue> ResolveMountRoot(const AssetMount& mount)
{
    std::error_code error;
    auto root = fs::canonical(mount.PhysicalRoot, error);
    if (error)
    {
        return std::unexpected(Issue(AssetIssueCategory::kUnreadable, mount.VirtualPrefix, {}, error.message()));
    }
    auto opened = detail::OpenRoot(root);
    if (!opened)
    {
        return std::unexpected(
            Issue(AssetIssueCategory::kUnreadable, mount.VirtualPrefix, {}, opened.error().message()));
    }
    return MountedRoot{.Path = std::move(root), .Folder = *std::move(opened)};
}

[[nodiscard]] std::expected<FileContent, AssetIssue>
ReadResolved(const detail::Directory& folder, const fs::path& root, const fs::path& relative, std::string_view key,
             std::string* bytes, detail::ParentTraversal traversal = detail::ParentTraversal::kDisallow,
             std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max())
{
    const auto location = TryAssetPathUtf8(relative).value_or(std::string{});
    auto physical = detail::ResolveEntry(folder, folder, root, relative, key, location, true, traversal);
    if (!physical)
    {
        return std::unexpected(physical.error());
    }
    if (physical->Kind != detail::EntryKind::kFile)
    {
        return std::unexpected(Issue(AssetIssueCategory::kUnreadable, key, location, "非常规文件"));
    }
    auto content = ReadContent(physical->File, bytes, maxBytes);
    if (!content)
    {
        if (content.error() == std::errc::file_too_large)
        {
            return std::unexpected(Issue(AssetIssueCategory::kInputTooLarge, key, location, "输入超过读取大小限制"));
        }
        return std::unexpected(Issue(AssetIssueCategory::kUnreadable, key, location, content.error().message()));
    }
    content->ResolvedPath = std::move(physical->Relative);
    return std::move(*content);
}

[[nodiscard]] std::expected<void, AssetIssue> ReadVerified(const FileRecord& file, std::string* bytes,
                                                           std::uint64_t maxBytes)
{
    const auto location = TryAssetPathUtf8(file.OriginalPath).value_or(std::string{});
    if (file.Length > maxBytes)
    {
        return std::unexpected(Issue(AssetIssueCategory::kInputTooLarge, file.Key, location, "输入超过读取大小限制"));
    }
    const auto root = detail::OpenRoot(file.Root);
    if (!root || (*root)->Identity != file.RootIdentity)
    {
        return std::unexpected(
            Issue(AssetIssueCategory::kInputChanged, file.Key, location, "扫描后的挂载根已改变或无法打开"));
    }
    const auto traversal =
        file.Role == FileRole::kAuxiliary ? detail::ParentTraversal::kWithinMount : detail::ParentTraversal::kDisallow;
    const auto content = ReadResolved(*root, file.Root, file.OriginalPath, file.Key, bytes, traversal, maxBytes);
    if (!content)
    {
        return std::unexpected(Issue(AssetIssueCategory::kInputChanged, file.Key, location,
                                     "无法核对扫描时的输入：" + content.error().Reason));
    }
    if (content->Length != file.Length || content->Digest != file.Digest ||
        (file.PhysicalIdentity && content->Identity != file.PhysicalIdentity) ||
        (!file.ResolvedPath.empty() && content->ResolvedPath != file.ResolvedPath))
    {
        return std::unexpected(Issue(AssetIssueCategory::kInputChanged, file.Key, location, "输入在扫描后已改变"));
    }
    return {};
}
} // namespace

ScanResult ScanAssets(std::span<const AssetMount> mounts)
{
    Discovery discovery;
    std::map<std::string, std::vector<const AssetMount*>> prefixes;
    for (const auto& mount : mounts)
    {
        if (const auto folded = FoldMountPrefix(mount.VirtualPrefix))
        {
            prefixes[*folded].push_back(&mount);
        }
        else
        {
            discovery.Report(Issue(AssetIssueCategory::kInvalidPath, mount.VirtualPrefix, {}, "无效的挂载前缀"));
        }
    }
    for (const auto& [prefix, group] : prefixes)
    {
        if (group.size() != 1)
        {
            for (const auto* mount : group)
            {
                discovery.Report(
                    Issue(AssetIssueCategory::kPathCollision, mount->VirtualPrefix, {}, "挂载前缀重复或规范等价"));
            }
            continue;
        }
        const auto& mount = *group.front();
        const auto root = ResolveMountRoot(mount);
        if (!root)
        {
            discovery.Report(root.error());
            continue;
        }
        DiscoverMount(discovery, mount, *root);
    }
    ResolveConflicts(discovery);
    PairSidecars(discovery.Result);
    std::ranges::sort(discovery.Result.Issues,
                      [](const AssetIssue& left, const AssetIssue& right)
                      {
                          return std::tie(left.Key, left.Location, left.Category, left.Reason) <
                                 std::tie(right.Key, right.Location, right.Category, right.Reason);
                      });
    return std::move(discovery.Result);
}

std::expected<std::string, AssetIssue> ReadAssetInput(const FileRecord& file, std::uint64_t maxBytes)
{
    std::string bytes;
    if (const auto verified = ReadVerified(file, &bytes, maxBytes); !verified)
    {
        return std::unexpected(verified.error());
    }
    return bytes;
}

std::expected<void, AssetIssue> VerifyAssetInput(const FileRecord& file)
{
    return ReadVerified(file, nullptr, std::numeric_limits<std::uint64_t>::max());
}

std::expected<std::string, AssetIssue> ReadAssetInput(const AssetMount& mount, const fs::path& relative)
{
    const auto prefix = FoldMountPrefix(mount.VirtualPrefix);
    if (!prefix)
    {
        return std::unexpected(Issue(AssetIssueCategory::kInvalidPath, mount.VirtualPrefix, {}, "无效的挂载前缀"));
    }
    const auto root = ResolveMountRoot(mount);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    const auto key = HasPortableAssetPath(relative) ? LogicalKey(mount.VirtualPrefix, relative) : mount.VirtualPrefix;
    std::string bytes;
    const auto content = ReadResolved(root->Folder, root->Path, relative, key, &bytes);
    if (!content)
    {
        return std::unexpected(content.error());
    }
    return bytes;
}

std::expected<FileRecord, AssetIssue> ReadAssetInput(const FileRecord& source, const fs::path& relative,
                                                     std::span<const FileRecord> scannedFiles)
{
    const auto root = detail::OpenRoot(source.Root);
    if (!root || (*root)->Identity != source.RootIdentity)
    {
        return std::unexpected(Issue(AssetIssueCategory::kInputChanged, source.Key,
                                     TryAssetPathUtf8(relative).value_or(std::string{}),
                                     "扫描后的挂载根已改变或无法打开"));
    }
    const auto content =
        ReadResolved(*root, source.Root, relative, source.Key, nullptr, detail::ParentTraversal::kWithinMount);
    if (!content)
    {
        const auto normalized = relative.lexically_normal();
        if (content.error().Category == AssetIssueCategory::kUnreadable && HasPortableAssetPath(normalized))
        {
            const auto key = LogicalKey(source.MountPrefix, normalized);
            const auto observed = std::ranges::find(scannedFiles, key, &FileRecord::Key);
            // 折叠键可能匹配拼写不同的文件，按扫描记录自己的路径确认该观察已失效。
            if (observed != scannedFiles.end() && observed->RootIdentity == source.RootIdentity &&
                !VerifyAssetInput(*observed))
            {
                return std::unexpected(Issue(AssetIssueCategory::kInputChanged, source.Key, content.error().Location,
                                             "无法核对扫描时的辅助输入：" + content.error().Reason));
            }
        }
        return std::unexpected(content.error());
    }
    return FileRecord{
        .MountPrefix = source.MountPrefix,
        .Root = source.Root,
        .OriginalPath = relative,
        .Key = LogicalKey(source.MountPrefix, content->ResolvedPath),
        .Role = FileRole::kAuxiliary,
        .PairedKey = {},
        .Length = content->Length,
        .Digest = content->Digest,
        .RootIdentity = source.RootIdentity,
        .PhysicalIdentity = content->Identity,
        .ResolvedPath = content->ResolvedPath,
        .AccessKey = LogicalKey(source.MountPrefix, relative.lexically_normal()),
    };
}
} // namespace pg::asset_tools
