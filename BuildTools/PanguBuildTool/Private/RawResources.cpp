#include "RawResources.h"
#include "PathEncoding.h"

#include <AssetPath.h>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using Members = std::set<fs::path>;
using DirectoryEntries = std::map<fs::path, Members>;
using RetiringFiles = std::map<fs::path, fs::path>;
using plugin::PathToUtf8;

std::expected<Members, std::string> ReadMembers(const fs::path& source)
{
    Members paths;
    std::ifstream input{source};
    for (std::string name; std::getline(input, name);)
    {
        if (!name.empty())
        {
            fs::path member{std::u8string{name.begin(), name.end()}};
            if (member.has_root_path() || member != member.lexically_normal() || *member.begin() == ".." ||
                member.filename().empty())
            {
                return std::unexpected("Invalid asset deployment member: " + name);
            }
            paths.insert(std::move(member));
        }
    }
    if (!input.eof())
    {
        return std::unexpected("Cannot read asset deployment members: " + PathToUtf8(source));
    }
    return paths;
}

// 先认逐字相同的目录项；文件 ID 相同的多个硬链接不能据此互相认领。
fs::path ExistingEntry(const fs::path& requested, DirectoryEntries& directories, std::error_code& error)
{
    const auto status = fs::symlink_status(requested, error);
    if (status.type() == fs::file_type::not_found)
    {
        error.clear();
        return requested;
    }
    if (error || fs::is_symlink(status))
    {
        error = std::make_error_code(std::errc::invalid_argument);
        return {};
    }
    auto [directory, unread] = directories.try_emplace(requested.parent_path());
    if (unread)
    {
        for (fs::directory_iterator entry{directory->first, error}, end; !error && entry != end; entry.increment(error))
        {
            directory->second.insert(entry->path());
        }
    }
    if (error || directory->second.contains(requested))
    {
        return requested;
    }
    fs::path alias;
    for (const auto& sibling : directory->second)
    {
        if (!fs::is_symlink(sibling, error) && !error && fs::equivalent(sibling, requested, error))
        {
            if (!alias.empty())
            {
                error = std::make_error_code(std::errc::invalid_argument);
                return {};
            }
            alias = sibling;
        }
        if (error)
        {
            return {};
        }
    }
    if (alias.empty())
    {
        error = std::make_error_code(std::errc::invalid_argument);
    }
    return alias;
}

using Outcome = std::expected<void, std::string>;
enum class PathWalk : std::uint8_t
{
    kContinue,
    kStop,
};
using VisitOutcome = std::expected<PathWalk, std::string>;

Outcome VisitMember(const fs::path& root, const fs::path& key, DirectoryEntries& directories, const auto& visit)
{
    auto actual = root;
    std::error_code error;
    for (auto part = key.begin(); part != key.end();)
    {
        const auto name = *part++;
        actual = ExistingEntry(actual / name, directories, error);
        if (error)
        {
            return std::unexpected("Cannot resolve asset directory entry: " + PathToUtf8(root / key));
        }
        const auto checked = visit(actual, name, part == key.end());
        if (!checked)
        {
            return std::unexpected(checked.error());
        }
        if (*checked == PathWalk::kStop)
        {
            break;
        }
    }
    return {};
}

bool CanRetireDirectory(const fs::path& directory, const Members& retiring)
{
    if (!retiring.contains(directory))
    {
        return false;
    }
    std::error_code error;
    for (fs::recursive_directory_iterator entry{directory, error}, end; !error && entry != end; entry.increment(error))
    {
        if (!retiring.contains(entry->path()))
        {
            return false;
        }
    }
    return !error;
}

void CollectBlockers(const fs::path& actual, const RetiringFiles& retiring, Members& blockers)
{
    for (auto file = retiring.lower_bound(actual); file != retiring.end(); ++file)
    {
        const auto relative = file->first.lexically_relative(actual);
        if (relative.empty() || *relative.begin() == "..")
        {
            break;
        }
        blockers.insert(file->second);
    }
}

Outcome ProbeRawAssetSpellings(const fs::path& probe, const Members& desired)
{
    std::error_code error;
    if (!fs::create_directory(probe, error))
    {
        return std::unexpected("Cannot create raw asset spelling probe: " + PathToUtf8(probe, true));
    }
    Members created{probe};
    std::vector<fs::path> directories{probe};
    const auto prepare = [&] -> Outcome
    {
        for (const auto& member : desired)
        {
            auto path = probe;
            // 只重现路径拼写，叶节点也用空目录验证，不复制资源数据。
            for (const auto& part : member)
            {
                path /= part;
                if (created.contains(path))
                {
                    continue;
                }
                if (!fs::create_directory(path, error))
                {
                    return std::unexpected("Conflicting raw asset spelling on the deployment filesystem: " +
                                           PathToUtf8(member, true));
                }
                created.insert(path);
                directories.push_back(path);
            }
        }
        return {};
    };
    auto result = prepare();
    for (const auto& directory : std::views::reverse(directories))
    {
        fs::remove(directory, error);
        if (error && result)
        {
            result = std::unexpected("Cannot remove raw asset spelling probe: " + PathToUtf8(directory, true));
        }
    }
    return result;
}

Outcome CheckDesiredAssetSpellings(const fs::path& root, const fs::path& rawProbe, const Members& desired)
{
    std::map<std::u32string, std::string> spellings;
    for (const auto& key : desired)
    {
        fs::path prefix;
        for (const auto& component : key)
        {
            prefix /= component;
            const auto spelling = PathToUtf8(prefix, true);
            const auto [prior, added] = spellings.try_emplace(asset_tools::FoldAssetPath(prefix), spelling);
            if (!added && prior->second != spelling)
            {
                std::error_code error;
                if (rawProbe.parent_path() != root || rawProbe.filename().empty() || rawProbe.filename() == "." ||
                    rawProbe.filename() == ".." || !fs::is_directory(fs::symlink_status(root, error)) || error)
                {
                    return std::unexpected("Invalid raw asset spelling probe: " + PathToUtf8(rawProbe, true));
                }
                return ProbeRawAssetSpellings(rawProbe, desired);
            }
        }
    }
    return {};
}

} // namespace

std::expected<void, std::string> PreflightRawResources(const fs::path& root, const fs::path& outputs,
                                                       const fs::path& verifiedOwners,
                                                       const fs::path& requiredRetirements,
                                                       const fs::path& rawSpellingProbe)
{
    const auto desired = ReadMembers(outputs);
    const auto verified = ReadMembers(verifiedOwners);
    if (!desired || !verified)
    {
        return std::unexpected(desired ? verified.error() : desired.error());
    }
    Members owned;
    Members retiring;
    RetiringFiles retiringFiles;
    Members blockers;
    DirectoryEntries directories;
    for (const auto& key : *verified)
    {
        const auto collect = [&](const fs::path& actual, const fs::path&, bool file) -> VisitOutcome
        {
            if (file)
            {
                owned.insert(actual);
            }
            if (!desired->contains(key))
            {
                retiring.insert(actual);
                if (file)
                {
                    retiringFiles.emplace(actual, key);
                }
            }
            return PathWalk::kContinue;
        };
        if (auto checked = VisitMember(root, key, directories, collect); !checked)
        {
            return checked;
        }
    }
    if (auto checked = CheckDesiredAssetSpellings(root, rawSpellingProbe, *desired); !checked)
    {
        return checked;
    }
    for (const auto& key : *desired)
    {
        const auto inspect = [&](const fs::path& actual, const fs::path& name, bool file) -> VisitOutcome
        {
            std::error_code error;
            if (fs::exists(actual, error))
            {
                const bool directory = fs::is_directory(actual, error);
                if (error)
                {
                    return std::unexpected("Cannot inspect asset destination: " + PathToUtf8(actual));
                }
                if (file)
                {
                    if ((directory && CanRetireDirectory(actual, retiring)) || retiringFiles.contains(actual))
                    {
                        CollectBlockers(actual, retiringFiles, blockers);
                    }
                    else if (!owned.contains(actual))
                    {
                        return std::unexpected("Package resource destination occupied: " + PathToUtf8(actual));
                    }
                }
                else if (!directory || actual.filename() != name)
                {
                    if (directory ? CanRetireDirectory(actual, retiring) : retiringFiles.contains(actual))
                    {
                        // 目录项将被清退，现有文件后面的路径组件也不再需要检查。
                        CollectBlockers(actual, retiringFiles, blockers);
                        return PathWalk::kStop;
                    }
                    return std::unexpected("Cannot publish asset directory spelling while retaining contents: " +
                                           PathToUtf8(actual) + " for " + PathToUtf8(key));
                }
            }
            if (error)
            {
                return std::unexpected("Cannot inspect asset destination: " + PathToUtf8(actual));
            }
            return PathWalk::kContinue;
        };
        if (auto checked = VisitMember(root, key, directories, inspect); !checked)
        {
            return checked;
        }
    }
    std::ofstream report(requiredRetirements);
    for (const auto& blocker : blockers)
    {
        report << PathToUtf8(blocker, true) << '\n';
    }
    report.close();
    if (!report)
    {
        return std::unexpected("Cannot write required asset retirements: " + PathToUtf8(requiredRetirements));
    }
    return {};
}

namespace
{
std::unexpected<std::string> ResourceFailure(const fs::path& path, std::string_view operation,
                                             std::error_code error = {})
{
    auto message = std::string(operation) + ": " + PathToUtf8(path, true);
    if (error)
    {
        message += " (" + error.message() + ")";
    }
    return std::unexpected(std::move(message));
}

std::expected<bool, std::string> IsRegularOrMissing(const fs::path& path)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found)
    {
        return false;
    }
    if (error || !fs::is_regular_file(status))
    {
        return ResourceFailure(path, "Invalid package resource file slot", error);
    }
    return true;
}

enum class ResourceUndoKind : std::uint8_t
{
    kRename,
    kCreateDirectory,
};

struct ResourceUndo
{
    ResourceUndoKind Kind;
    fs::path Path;
    fs::path Destination;
    fs::perms Permissions = fs::perms::unknown;
};

class ResourceMoves final
{
public:
    explicit ResourceMoves(fs::path backupRoot)
        : BackupRoot(std::move(backupRoot))
    {
    }

    Outcome Move(const fs::path& source, const fs::path& destination)
    {
        auto available = IsRegularOrMissing(destination);
        if (!available)
        {
            return std::unexpected(std::move(available).error());
        }
        if (*available)
        {
            return ResourceFailure(destination, "Package resource destination is already occupied");
        }
        std::error_code error;
        fs::rename(source, destination, error);
        if (error)
        {
            return ResourceFailure(source, "Cannot move package resource file", error);
        }
        Changes.push_back({.Kind = ResourceUndoKind::kRename, .Path = destination, .Destination = source});
        return {};
    }

    Outcome Backup(const fs::path& path)
    {
        const auto exists = IsRegularOrMissing(path);
        if (!exists)
        {
            return std::unexpected(exists.error());
        }
        if (!*exists)
        {
            return ResourceFailure(path, "Owned resource required for retirement disappeared");
        }
        auto retired = BackupRoot / std::to_string(Backups.size());
        if (auto moved = Move(path, retired); !moved)
        {
            return moved;
        }
        Backups.push_back(std::move(retired));
        return {};
    }

    Outcome PruneParents(const fs::path& path, const fs::path& root)
    {
        for (auto directory = path.parent_path(); directory != root; directory = directory.parent_path())
        {
            std::error_code error;
            const bool empty = fs::is_empty(directory, error);
            if (error)
            {
                return ResourceFailure(directory, "Cannot inspect retired resource directory", error);
            }
            if (!empty)
            {
                break;
            }
            const auto permissions = fs::status(directory, error).permissions();
            if (error || !fs::remove(directory, error))
            {
                return ResourceFailure(directory, "Cannot remove retired resource directory", error);
            }
            Changes.push_back({
                .Kind = ResourceUndoKind::kCreateDirectory,
                .Path = directory,
                .Destination = {},
                .Permissions = permissions,
            });
        }
        return {};
    }

    Outcome Rollback() const
    {
        std::string failures;
        for (const auto& change : std::views::reverse(Changes))
        {
            std::error_code error;
            switch (change.Kind)
            {
            case ResourceUndoKind::kRename:
            {
                const auto available = IsRegularOrMissing(change.Destination);
                if (available && !*available)
                {
                    fs::rename(change.Path, change.Destination, error);
                }
                else
                {
                    error = std::make_error_code(std::errc::file_exists);
                }
                break;
            }
            case ResourceUndoKind::kCreateDirectory:
                if (fs::create_directory(change.Path, error))
                {
                    fs::permissions(change.Path, change.Permissions, error);
                }
                break;
            }
            if (error)
            {
                failures += "\n" + ResourceFailure(change.Path, "Cannot restore package resource", error).error();
            }
        }
        if (!failures.empty())
        {
            return std::unexpected(std::move(failures));
        }
        return {};
    }

    void DiscardBackups() const
    {
        std::error_code unused;
        for (const auto& backup : Backups)
        {
            fs::remove(backup, unused);
        }
        fs::remove(BackupRoot, unused);
    }

private:
    fs::path BackupRoot;
    std::vector<fs::path> Backups;
    std::vector<ResourceUndo> Changes;
};

Outcome RetireOwnedAssetSet(const fs::path& root, const Members& members, ResourceMoves& moves)
{
    DirectoryEntries directories;
    for (const auto& member : members)
    {
        const auto verify = [](const fs::path& path, const fs::path&, bool file) -> VisitOutcome
        {
            std::error_code error;
            const auto status = fs::symlink_status(path, error);
            if (error || (file ? !fs::is_regular_file(status) : !fs::is_directory(status)))
            {
                return ResourceFailure(path, "Obsolete asset does not match its planned path", error);
            }
            return PathWalk::kContinue;
        };
        if (auto checked = VisitMember(root, member, directories, verify); !checked)
        {
            return checked;
        }
    }
    for (const auto& member : members)
    {
        const auto path = root / member;
        if (auto backedUp = moves.Backup(path); !backedUp)
        {
            return backedUp;
        }
        if (auto pruned = moves.PruneParents(path, root); !pruned)
        {
            return pruned;
        }
    }
    return {};
}

} // namespace
std::expected<void, std::string> RetireRawResources(const RawResourceRetirement& retirement)
{
    const auto copies = ReadMembers(retirement.Copies);
    const auto records = ReadMembers(retirement.Records);
    if (!copies || !records)
    {
        return std::unexpected(copies ? records.error() : copies.error());
    }
    for (const auto& root : {retirement.Root, retirement.Owned})
    {
        std::error_code error;
        if (!fs::is_directory(fs::symlink_status(root, error)) || error)
        {
            return ResourceFailure(root, "Invalid obsolete asset root", error);
        }
    }
    std::error_code error;
    if (!fs::create_directory(retirement.Backup, error))
    {
        return ResourceFailure(retirement.Backup, "Cannot prepare asset rollback directory", error);
    }
    ResourceMoves moves(retirement.Backup);
    auto result = RetireOwnedAssetSet(retirement.Root, *copies, moves);
    if (result)
    {
        result = RetireOwnedAssetSet(retirement.Owned, *records, moves);
    }
    if (!result)
    {
        if (auto restored = moves.Rollback(); !restored)
        {
            return std::unexpected(std::move(result).error() + std::move(restored).error());
        }
    }
    moves.DiscardBackups();
    return result;
}
} // namespace pg::build
