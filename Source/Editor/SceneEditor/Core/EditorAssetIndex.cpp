#include "EditorAssetIndex.h"

#include <AssetAnalysisTypes.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <Error.h>
#include <PanguPlatform.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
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

[[nodiscard]] std::unexpected<Error> ScanFailed(std::error_code error)
{
    constexpr auto kAssetIndexDomain = ErrorDomainId::Constant<0x70672e6173696478ULL>();
    constexpr std::uint32_t kScanFailed = 1;
    return std::unexpected(Error{kAssetIndexDomain, kScanFailed, FileError(error)});
}

} // namespace

scene::AssetId EditorAssetIndex::PreviousIdentity(std::string_view key) const
{
    const auto found = KnownSources.find(key);
    return found != KnownSources.end() ? found->second : scene::AssetId{};
}

pg::Status EditorAssetIndex::RefreshAuthor(const asset_tools::AuthorProject& project)
{
    const bool newProject = Author() == nullptr || Author()->ProjectId() != project.ProjectId() ||
                            Author()->ProjectRoot() != project.ProjectRoot();
    const auto previous = Disk().Snapshot;
    ++Revision;
    // 已解析的挂载不能因目录被替换成链接而转向未授权位置。
    for (const auto& mount : project.Scan().Mounts)
    {
        std::error_code error;
        const auto current = std::filesystem::canonical(mount.PhysicalRoot, error);
        if (!error && current != mount.PhysicalRoot)
        {
            AuthorView.Invalidate();
            return ScanFailed(std::make_error_code(std::errc::permission_denied));
        }
    }
    const auto& disk = AuthorView.RefreshAuthor(project);
    if (disk.Stale || !disk.Snapshot)
    {
        return ScanFailed(std::make_error_code(std::errc::io_error));
    }

    IndexedEntries.clear();
    if (newProject)
    {
        KnownSources.clear();
        Recovery.clear();
    }
    else if (previous)
    {
        // 外部工具只移动源文件时，旧键的身份随同一个实体传递，不能把已知丢失当成新建。
        std::map<std::array<std::uint64_t, 3>, scene::AssetId> known;
        for (const auto& file : previous->ObservedFiles())
        {
            const auto id = PreviousIdentity(file.Key);
            if (file.Role == asset_tools::FileRole::kExternalSource && file.PhysicalIdentity && id.IsValid())
            {
                known.emplace(*file.PhysicalIdentity, id);
            }
        }
        for (const auto& file : disk.Snapshot->ObservedFiles())
        {
            if (file.Role == asset_tools::FileRole::kExternalSource && file.PairedKey.empty() && file.PhysicalIdentity)
            {
                if (const auto found = known.find(*file.PhysicalIdentity); found != known.end())
                {
                    KnownSources.insert_or_assign(file.Key, found->second);
                }
            }
        }
    }
    // 移动或移出一整对、删除后原路径可重新使用。仍有源或伴随文件时保留恢复依据。
    std::erase_if(KnownSources,
                  [&](const auto& item)
                  {
                      return disk.Snapshot->FindFile(item.first).empty() &&
                             disk.Snapshot->FindFile(item.first + ".meta").empty();
                  });
    IndexedEntries.reserve(disk.Statistics.SourceCount);
    for (const auto* source : disk.Snapshot->FindSources())
    {
        const auto& analysis = source->Analysis;
        if (analysis.Id.IsValid() && source->Status != asset_tools::AssetStatus::kConflict)
        {
            KnownSources.insert_or_assign(analysis.Key, analysis.Id);
        }
        IndexedEntries.push_back({
            .Key = analysis.Key,
            .Kind = analysis.Kind,
            .Id = analysis.Id,
            .Status = source->Status,
            .Build = source->Status == asset_tools::AssetStatus::kValid ? AssetBuildState::kUnknown
                                                                        : AssetBuildState::kBlocked,
            .Issues = analysis.Issues,
            .Tags = analysis.Tags,
            .EffectiveSettings = analysis.EffectiveSettings,
        });
    }
    return {};
}

std::vector<AssetRow> EditorAssetIndex::SearchAuthor(const AssetQuery& query) const
{
    std::vector<AssetRow> rows;
    if (Author() == nullptr || !Disk().Snapshot)
    {
        return rows;
    }
    const auto selection = Author()->Selection();
    const auto name = asset::detail::FoldName(query.Name);
    const auto& snapshot = *Disk().Snapshot;
    for (const auto* source :
         snapshot.FindSources({.Kind = query.Kind, .Name = name, .Status = query.Status, .Tag = query.Tag}))
    {
        const auto& analysis = source->Analysis;
        if (query.Id && *query.Id != analysis.Id)
        {
            continue;
        }
        const auto files = snapshot.FindFile(analysis.Key);
        std::optional<asset_tools::AssetDomain> domain;
        if (files.size() == 1)
        {
            const auto mount = std::ranges::find(selection.Mounts, files.front()->MountPrefix,
                                                 &asset_tools::AssetMount::VirtualPrefix);
            if (mount != selection.Mounts.end())
            {
                const auto owners = selection.Domains.Owners;
                const auto owner =
                    std::ranges::find_if(owners, [&](const auto& policy) { return policy.Owner.Id == mount->Owner; });
                if (owner != owners.end())
                {
                    domain = owner->Owner.Domain;
                }
            }
        }
        if (query.Domain && query.Domain != domain)
        {
            continue;
        }
        if (const auto* entry = FindEntry(analysis.Key))
        {
            rows.push_back({
                *entry,
                domain,
                PreviousIdentity(entry->Key),
                files.size() == 1 && files.front()->Role == asset_tools::FileRole::kExternalSource &&
                    files.front()->PairedKey.empty(),
                analysis.SettingsTrace,
            });
        }
    }
    return rows;
}

void EditorAssetIndex::Invalidate() noexcept
{
    ++Revision;
    AuthorView.Invalidate();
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
