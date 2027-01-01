#include "AssetFileTransaction.h"
#include "AssetEdits.h"
#include <AssetFileSystem.h>
#include <AssetPath.h>
#include <AssetScan.h>
#include <Error.h>
#include <Result.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

namespace pg::editor::detail
{
namespace fs = std::filesystem;
namespace files = asset_tools::detail;
using asset_tools::FileRecord;

std::optional<FileRecord> InspectEditFile(const fs::path& path)
{
    const auto parent = files::OpenRoot(path.parent_path());
    if (!parent)
    {
        return {};
    }
    const auto opened = OpenEditFile(**parent, path.filename(), files::EditAccess::kRead);
    if (!opened)
    {
        return {};
    }
    FileRecord anchor{};
    anchor.Root = path.parent_path();
    anchor.RootIdentity = (*parent)->Identity;
    const auto record = ReadAssetInput(anchor, path.filename());
    if (!record || !record->PhysicalIdentity || opened->Identity() != *record->PhysicalIdentity ||
        record->ResolvedPath != path.filename())
    {
        return {};
    }
    return *record;
}

namespace
{
[[nodiscard]] pg::Status Available(const files::AssetDirectory& parent, const fs::path& name)
{
    const auto listing = ListDirectory(parent);
    if (listing.Error)
    {
        return std::unexpected(MakeAssetEditError(AssetEditFailure::kTargetPath));
    }
    const auto key = asset_tools::FoldAssetPath(name);
    for (const auto& entry : listing.Entries)
    {
        if (!asset_tools::TryAssetPathUtf8(entry.Name))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kTargetPath));
        }
        if (asset_tools::FoldAssetPath(entry.Name) == key)
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kTargetOccupied));
        }
    }
    return {};
}

[[nodiscard]] fs::path TemporaryName()
{
    static std::atomic<std::uint64_t> sequence{};
    return std::format(".pangu-edit-{}-{}.tmp", std::chrono::steady_clock::now().time_since_epoch().count(),
                       sequence.fetch_add(1, std::memory_order_relaxed));
}

[[nodiscard]] files::Directory Bind(const fs::path& path, const EditIdentity& id)
{
    const auto opened = files::OpenRoot(path);
    return opened && (*opened)->Identity == id ? *opened : nullptr;
}

struct JournalEntry
{
    files::Directory Parent;
    files::Directory Destination;
    fs::path Name;
    fs::path Target;
    files::AssetFile Handle;
    FileRecord Version;
    bool Created{};
    bool Removed{};
    bool Published{};

    [[nodiscard]] bool Prepare(const FileChange& change)
    {
        Created = !change.From;
        Removed = change.To.empty();
        if (!Removed)
        {
            Destination = Bind(change.To.parent_path(), change.Parent);
            Target = change.To.filename();
            if (!Destination)
            {
                return false;
            }
        }
        if (Created)
        {
            Parent = Destination;
            Name = TemporaryName();
            Version.Root = change.To.parent_path();
            Version.OriginalPath = Name;
            auto file = OpenEditFile(*Parent, Name, files::EditAccess::kStage);
            if (!file)
            {
                return false;
            }
            Handle = std::move(*file);
            if (!WriteEditFile(Handle, change.Bytes))
            {
                return false;
            }
            const auto staged = InspectEditFile(change.To.parent_path() / Name);
            if (!staged || !staged->PhysicalIdentity || staged->Length != change.Bytes.size() ||
                Handle.Identity() != *staged->PhysicalIdentity)
            {
                return false;
            }
            Version = *staged;
            const auto bytes = ReadAssetInput(Version, change.Bytes.size());
            return bytes && *bytes == change.Bytes;
        }
        Version = *change.From;
        Parent = Bind(Version.Root, Version.RootIdentity);
        Name = Version.OriginalPath;
        if (!Parent)
        {
            return false;
        }
        auto file = OpenEditFile(*Parent, Name, files::EditAccess::kTransfer);
        if (!file || !Version.PhysicalIdentity || file->Identity() != *Version.PhysicalIdentity)
        {
            return false;
        }
        Handle = std::move(*file);
        if (Removed)
        {
            Destination = Parent;
            Target = TemporaryName();
        }
        return true;
    }

    [[nodiscard]] pg::Status Publish(const FileChange& change)
    {
        const auto& root = Removed ? Version.Root : change.To.parent_path();
        if (!VerifyAssetInput(Version) || !Bind(root, Destination->Identity))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kInputsChanged));
        }
        if (auto available = Available(*Destination, Target); !available)
        {
            return available;
        }
        if (!TransferEditFile(*Parent, Name, Handle, *Destination, Target))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kPublish));
        }
        Published = true;
        Version.Root = root;
        Version.RootIdentity = Destination->Identity;
        Version.OriginalPath = Target;
        Version.ResolvedPath = Target;
        if (!VerifyAssetInput(Version))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kInputsChanged));
        }
        return {};
    }

    [[nodiscard]] bool Rollback()
    {
        if (!Published)
        {
            return !Created || Handle.Native() == files::AssetFile::kClosed || RemoveEditFile(*Parent, Name, Handle);
        }
        if (!VerifyAssetInput(Version))
        {
            return false;
        }
        if (Created)
        {
            const auto removed = RemoveEditFile(*Destination, Target, Handle);
            // Windows 最后一个句柄关闭后才释放同名目录项，随后才可恢复备份。
            Handle = {};
            return removed;
        }
        return Available(*Parent, Name) && TransferEditFile(*Destination, Target, Handle, *Parent, Name);
    }
};
} // namespace

pg::Status NameAvailable(const fs::path& path)
{
    const auto parent = files::OpenRoot(path.parent_path());
    if (!parent)
    {
        return std::unexpected(MakeAssetEditError(AssetEditFailure::kTargetPath));
    }
    return Available(**parent, path.filename());
}

pg::Status CommitAssetFiles(std::span<const FileChange> changes, const EditCheckpoint& checkpoint,
                            const std::function<pg::Status()>& verify, const std::function<bool()>& refresh,
                            std::vector<fs::path>& recovery)
{
    std::vector<JournalEntry> journal;
    const auto rollback = [&](pg::Error cause) -> pg::Status
    {
        for (auto& item : journal | std::views::reverse)
        {
            if (!item.Rollback())
            {
                recovery.push_back(item.Version.Root / item.Version.OriginalPath);
            }
        }
        return std::unexpected(recovery.empty() ? cause : MakeAssetEditError(AssetEditFailure::kRecovery));
    };
    if (auto checked = verify(); !checked)
    {
        return checked;
    }
    journal.reserve(changes.size());
    for (const auto& change : changes)
    {
        if (!journal.emplace_back().Prepare(change))
        {
            return rollback(MakeAssetEditError(AssetEditFailure::kStaging));
        }
    }
    if (const auto checked = verify(); !checked)
    {
        return rollback(checked.error());
    }
    for (const auto [i, change] : std::views::enumerate(changes))
    {
        const auto row = static_cast<std::size_t>(i);
        if (const auto published = journal.at(row).Publish(change); !published)
        {
            return rollback(published.error());
        }
        if (checkpoint && !checkpoint(row + 1))
        {
            return rollback(MakeAssetEditError(AssetEditFailure::kPublish));
        }
    }
    if (!refresh() ||
        !std::ranges::all_of(journal, [](const auto& item) { return VerifyAssetInput(item.Version).has_value(); }))
    {
        return rollback(MakeAssetEditError(AssetEditFailure::kRefresh));
    }
    // 至此新快照已验证。仅清理仍匹配本次身份的旧备份，绝不按作者原路径删除文件。
    for (const auto& item : journal)
    {
        if (item.Removed &&
            (!VerifyAssetInput(item.Version) || !RemoveEditFile(*item.Destination, item.Target, item.Handle)))
        {
            recovery.push_back(item.Version.Root / item.Version.OriginalPath);
        }
    }
    return {};
}
} // namespace pg::editor::detail
