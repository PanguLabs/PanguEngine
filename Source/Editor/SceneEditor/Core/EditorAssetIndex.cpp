#include "EditorAssetIndex.h"
#include "SceneSourceFile.h"

#include <Error.h>
#include <PanguPlatform.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
namespace fs = std::filesystem;

struct AssetFormat
{
    std::string_view Suffix;
    AssetKind Kind;
};

constexpr std::array kFormats{
    AssetFormat{.Suffix = ".scene.json", .Kind = AssetKind::kScene},
    AssetFormat{.Suffix = ".prefab.json", .Kind = AssetKind::kPrefab},
    AssetFormat{.Suffix = ".gltf", .Kind = AssetKind::kMesh},
    AssetFormat{.Suffix = ".png", .Kind = AssetKind::kTexture},
};

[[nodiscard]] std::string KeyFor(const fs::path& path)
{
    const auto encoded = path.generic_u8string();
    return {encoded.begin(), encoded.end()};
}

[[nodiscard]] NativeErrorCode FileError(std::error_code error)
{
    constexpr NativeErrorSourceId kErrno{0x6572726e6fULL};
#if PG_PLATFORM_WINDOWS
    constexpr NativeErrorSourceId kWin32{0x77696e3332ULL};
    if (error.category() == std::system_category())
    {
        return {.Source = kWin32, .Value = error.value()};
    }
#endif
    return {.Source = kErrno, .Value = error.value()};
}

[[nodiscard]] AssetIssue IssueAt(AssetIssueReason reason, std::string_view key,
                                 std::optional<NativeErrorCode> native = std::nullopt)
{
    return {.Reason = reason, .Paths = {std::string{key}}, .Native = native};
}

[[nodiscard]] std::optional<fs::path> ExpandDanglingLink(const fs::path& root, const fs::path& path)
{
    // weakly_canonical 保留缺失组件的拼写，其中可能包含悬空的文件或目录链接。
    for (auto prefix = path; prefix != root; prefix = prefix.parent_path())
    {
        std::error_code error;
        const auto target = fs::read_symlink(prefix, error);
        if (error)
        {
            continue;
        }
        auto expanded = prefix.parent_path() / target;
        if (prefix != path)
        {
            expanded /= path.lexically_relative(prefix);
        }
        return expanded;
    }
    return std::nullopt;
}

[[nodiscard]] std::expected<fs::path, AssetIssue> ResolveWithin(const fs::path& root, const fs::path& path,
                                                                std::string_view key)
{
    constexpr int kMaxLinkHops = 40;
    auto candidate = path;
    for (int hops = 0; hops < kMaxLinkHops; ++hops)
    {
        std::error_code error;
        auto resolved = fs::canonical(candidate, error);
        const bool exists = !error;
        if (!exists)
        {
            if (error != std::errc::no_such_file_or_directory && error != std::errc::not_a_directory)
            {
                return std::unexpected(IssueAt(AssetIssueReason::kUnreadable, key, FileError(error)));
            }
            resolved = fs::weakly_canonical(candidate, error);
            if (error)
            {
                return std::unexpected(IssueAt(AssetIssueReason::kUnreadable, key, FileError(error)));
            }
        }
        if (!std::ranges::starts_with(resolved, root))
        {
            return std::unexpected(IssueAt(AssetIssueReason::kOutsideRoot, key));
        }
        if (exists)
        {
            // 展开悬空链接仅用于越界诊断，不能用重新解析的目标替代原始路径。
            if (hops == 0)
            {
                return resolved;
            }
            return path;
        }
        auto expanded = ExpandDanglingLink(root, resolved);
        if (!expanded)
        {
            return path;
        }
        candidate = std::move(*expanded);
    }
    return std::unexpected(IssueAt(AssetIssueReason::kUnreadable, key));
}

[[nodiscard]] std::optional<scene::DocumentKind> DocumentKindFor(AssetKind kind)
{
    switch (kind)
    {
    case AssetKind::kScene:
        return scene::DocumentKind::kScene;
    case AssetKind::kPrefab:
        return scene::DocumentKind::kPrefab;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] std::expected<scene::AssetId, AssetIssueReason> ReadIdentity(const fs::path& path, AssetKind kind)
{
    const auto documentKind = DocumentKindFor(kind);
    if (!documentKind)
    {
        return scene::AssetId{};
    }
    const auto bytes = detail::ReadSceneSourceFile(path);
    if (!bytes)
    {
        return std::unexpected(AssetIssueReason::kUnreadable);
    }
    const auto document = scene::DecodeDocument(*bytes);
    if (!document || document->Kind != *documentKind)
    {
        return std::unexpected(AssetIssueReason::kInvalidDocument);
    }
    return document->Asset;
}

[[nodiscard]] std::unexpected<Error> ScanFailed(std::error_code error)
{
    constexpr auto kAssetIndexDomain = ErrorDomainId::Constant<0x70672e6173696478ULL>();
    constexpr std::uint32_t kScanFailed = 1;
    return std::unexpected(Error{kAssetIndexDomain, kScanFailed, FileError(error)});
}

[[nodiscard]] constexpr auto FormatFor(std::string_view key)
{
    return std::ranges::find_if(kFormats, [key](const AssetFormat& format) { return key.ends_with(format.Suffix); });
}
} // namespace

pg::Status EditorAssetIndex::Refresh(const fs::path& assetRoot, std::span<const DeclaredAsset> declared)
{
    std::error_code error;
    const auto root = fs::canonical(assetRoot, error);
    if (error)
    {
        return ScanFailed(error);
    }
    EditorAssetIndex next;
    const auto scanned = next.Scan(root, declared);
    if (scanned)
    {
        *this = std::move(next);
    }
    return scanned;
}

std::expected<fs::path, AssetIssue> EditorAssetIndex::ResolveProjectAssets(const fs::path& projectRoot)
{
    const auto root = ResolveWithin(projectRoot, projectRoot / "Assets", "Assets");
    if (!root)
    {
        return root;
    }
    if (*root == projectRoot)
    {
        return std::unexpected(IssueAt(AssetIssueReason::kOutsideRoot, "Assets"));
    }
    return *root;
}

std::expected<void, AssetIssue> EditorAssetIndex::RefreshProject(const fs::path& projectRoot,
                                                                 std::span<const DeclaredAsset> declared)
{
    const auto root = ResolveProjectAssets(projectRoot);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    EditorAssetIndex next;
    std::error_code error;
    const bool empty = declared.empty() && !fs::exists(*root, error) && !error;
    if (error)
    {
        return std::unexpected(IssueAt(AssetIssueReason::kUnreadable, "Assets", FileError(error)));
    }
    if (!empty)
    {
        if (const auto scanned = next.Scan(*root, declared); !scanned)
        {
            return std::unexpected(IssueAt(AssetIssueReason::kUnreadable, "Assets", scanned.error().Native()));
        }
    }
    const auto confirmed = ResolveProjectAssets(projectRoot);
    if (!confirmed)
    {
        return std::unexpected(confirmed.error());
    }
    if (*confirmed != *root)
    {
        return std::unexpected(IssueAt(AssetIssueReason::kUnreadable, "Assets"));
    }
    *this = std::move(next);
    return {};
}

pg::Status EditorAssetIndex::Scan(const fs::path& root, std::span<const DeclaredAsset> declared)
{
    std::error_code error;
    std::set<std::string> discovered;
    auto cursor = fs::recursive_directory_iterator(root, error);
    const auto end = fs::recursive_directory_iterator{};
    for (; cursor != end && !error; cursor.increment(error))
    {
        const auto path = cursor->path();
        const auto key = KeyFor(path.lexically_relative(root));
        const auto resolved = ResolveWithin(root, path, key);
        if (!resolved)
        {
            cursor.disable_recursion_pending();
            IndexedIssues.push_back(resolved.error());
            discovered.insert(key);
            continue;
        }

        // 真实目录会由原路径枚举。跳过目录别名，也防止链接或 Junction 形成循环。
        if (*resolved != path)
        {
            cursor.disable_recursion_pending();
        }
        const auto format = FormatFor(key);
        if (format == kFormats.end())
        {
            continue;
        }
        const auto portable = asset::NormalizeAssetPath(key, format->Suffix);
        if (!portable || KeyFor(*portable) != key)
        {
            IndexedIssues.push_back(IssueAt(AssetIssueReason::kInvalidPath, key));
            continue;
        }

        std::error_code fileError;
        if (!fs::is_regular_file(*resolved, fileError))
        {
            if (fileError)
            {
                IndexedIssues.push_back(IssueAt(AssetIssueReason::kUnreadable, key, FileError(fileError)));
            }
            continue;
        }
        const auto identity = ReadIdentity(*resolved, format->Kind);
        if (!identity)
        {
            IndexedIssues.push_back(IssueAt(identity.error(), key));
        }
        discovered.insert(key);
        IndexedEntries.push_back(
            {.Key = key, .Kind = format->Kind, .Exists = true, .Id = identity.value_or(scene::AssetId{})});
    }
    if (error)
    {
        return ScanFailed(error);
    }

    for (const auto& item : declared)
    {
        const auto format = std::ranges::find(kFormats, item.Kind, &AssetFormat::Kind);
        if (format == kFormats.end())
        {
            continue;
        }
        const auto path = asset::NormalizeAssetPath(item.Key, format->Suffix);
        if (!path)
        {
            IndexedIssues.push_back(IssueAt(AssetIssueReason::kInvalidPath, item.Key));
            continue;
        }
        const auto key = KeyFor(*path);
        if (!discovered.insert(key).second)
        {
            continue;
        }
        const auto resolved = ResolveWithin(root, root / *path, key);
        if (!resolved)
        {
            IndexedIssues.push_back(resolved.error());
            continue;
        }
        std::error_code fileError;
        if (fs::is_regular_file(*resolved, fileError))
        {
            continue;
        }
        if (fileError && fileError != std::errc::no_such_file_or_directory && fileError != std::errc::not_a_directory)
        {
            IndexedIssues.push_back(IssueAt(AssetIssueReason::kUnreadable, key, FileError(fileError)));
            continue;
        }
        IndexedIssues.push_back(IssueAt(AssetIssueReason::kMissing, key));
        IndexedEntries.push_back({.Key = key, .Kind = item.Kind, .Exists = false, .Id = {}});
    }

    std::ranges::sort(IndexedEntries, {}, &AssetEntry::Key);
    std::map<scene::AssetId, std::vector<std::string>> pathsById;
    for (const auto& entry : IndexedEntries)
    {
        if (entry.Id.IsValid())
        {
            pathsById[entry.Id].push_back(entry.Key);
        }
    }
    for (auto& [id, paths] : pathsById)
    {
        if (paths.size() > 1)
        {
            IndexedIssues.push_back(
                {.Reason = AssetIssueReason::kDuplicateIdentity, .Id = id, .Paths = std::move(paths)});
        }
    }
    std::ranges::sort(IndexedIssues, {}, &AssetIssue::Paths);
    return {};
}

std::expected<scene::AssetId, AssetIssue> EditorAssetIndex::FindScene(std::string_view key) const
{
    const auto format = FormatFor(key);
    if (format == kFormats.end())
    {
        return std::unexpected(IssueAt(AssetIssueReason::kInvalidPath, key));
    }
    const auto path = asset::NormalizeAssetPath(std::string{key}, format->Suffix);
    if (!path)
    {
        return std::unexpected(IssueAt(AssetIssueReason::kInvalidPath, key));
    }
    const auto normalized = KeyFor(*path);
    if (format->Kind != AssetKind::kScene)
    {
        return std::unexpected(IssueAt(AssetIssueReason::kNotScene, normalized));
    }

    const auto issue = std::ranges::find_if(IndexedIssues, [&normalized](const AssetIssue& candidate)
                                            { return std::ranges::contains(candidate.Paths, normalized); });
    if (issue != IndexedIssues.end())
    {
        return std::unexpected(*issue);
    }
    const auto blockedDirectory = std::ranges::find_if(
        IndexedIssues,
        [&normalized](const AssetIssue& candidate)
        {
            return candidate.Reason == AssetIssueReason::kOutsideRoot &&
                   std::ranges::any_of(candidate.Paths,
                                       [&normalized](const std::string& path)
                                       {
                                           return normalized.starts_with(path) &&
                                                  std::string_view{normalized}.substr(path.size()).starts_with('/');
                                       });
        });
    if (blockedDirectory != IndexedIssues.end())
    {
        return std::unexpected(*blockedDirectory);
    }
    if (const auto* entry = FindEntry(normalized))
    {
        return entry->Id;
    }
    return std::unexpected(IssueAt(AssetIssueReason::kMissing, normalized));
}

std::expected<fs::path, AssetIssue> EditorAssetIndex::ResolveDocumentPath(const fs::path& assetRoot,
                                                                          std::string_view key)
{
    return ResolveWithin(assetRoot, assetRoot / fs::path{std::u8string{key.begin(), key.end()}}, key);
}

const AssetEntry* EditorAssetIndex::FindEntry(std::string_view key) const noexcept
{
    const auto entry = std::ranges::lower_bound(IndexedEntries, key, {}, &AssetEntry::Key);
    return entry != IndexedEntries.end() && entry->Key == key ? &*entry : nullptr;
}

std::vector<AssetEntry> EditorAssetIndex::Search(std::string_view query) const
{
    std::string normalized(query);
    std::ranges::replace(normalized, '\\', '/');
    normalized = asset::detail::FoldName(std::move(normalized));
    std::vector<AssetEntry> matches;
    std::ranges::copy_if(IndexedEntries, std::back_inserter(matches), [&normalized](const AssetEntry& entry)
                         { return asset::detail::FoldName(entry.Key).contains(normalized); });
    return matches;
}
} // namespace pg::editor
