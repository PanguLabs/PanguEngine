#include "RenderAssetDeployment.h"
#include "PathEncoding.h"
#include "ProjectManifest.h"
#include "RenderAssetPayload.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <ranges>
#include <set>
#include <span>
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
    project::AssetDirectorySpellings spellings;
    for (const auto& key : desired)
    {
        if (auto checked = spellings.AddParents(rawProbe.empty() ? key : key / "."); !checked)
        {
            if (!rawProbe.empty())
            {
                std::error_code error;
                if (rawProbe.parent_path() != root || rawProbe.filename().empty() || rawProbe.filename() == "." ||
                    rawProbe.filename() == ".." || !fs::is_directory(fs::symlink_status(root, error)) || error)
                {
                    return std::unexpected("Invalid raw asset spelling probe: " + PathToUtf8(rawProbe, true));
                }
                return ProbeRawAssetSpellings(rawProbe, desired);
            }
            return std::unexpected(PathToUtf8(key) + " " + checked.error());
        }
    }
    return {};
}

Outcome CollectExcludedFiles(const fs::path& root, const fs::path& exclusions, DirectoryEntries& directories,
                             const RetiringFiles& retiringFiles, Members& blockers)
{
    const auto excluded = ReadMembers(exclusions);
    if (!excluded)
    {
        return std::unexpected(excluded.error());
    }
    for (const auto& key : *excluded)
    {
        const auto inspect = [&](const fs::path& actual, const fs::path&, bool file) -> VisitOutcome
        {
            std::error_code error;
            const auto status = fs::symlink_status(actual, error);
            if (status.type() == fs::file_type::not_found)
            {
                return PathWalk::kStop;
            }
            if (error)
            {
                return std::unexpected("Cannot inspect excluded package member: " + PathToUtf8(actual));
            }
            if (!file)
            {
                return fs::is_directory(status) ? PathWalk::kContinue : PathWalk::kStop;
            }
            const auto owner = retiringFiles.find(actual);
            if (!fs::is_regular_file(status) || owner == retiringFiles.end())
            {
                return std::unexpected("Excluded package destination occupied: " + PathToUtf8(actual));
            }
            // 排除键可用另一种拼写访问同一目录项，按原归属键校验摘要与执行清退。
            blockers.insert(owner->second);
            return PathWalk::kContinue;
        };
        if (auto checked = VisitMember(root, project::PackageMemberSpelling(root, key), directories, inspect); !checked)
        {
            return checked;
        }
    }
    return {};
}
} // namespace

std::expected<void, std::string> PreflightRenderAssetDeployment(const fs::path& root, const fs::path& outputs,
                                                                const fs::path& verifiedOwners,
                                                                const fs::path& requiredRetirements,
                                                                const fs::path& rawSpellingProbe,
                                                                const fs::path& excludedMembers)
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
                        return std::unexpected("Compiled asset deployment destination occupied: " + PathToUtf8(actual));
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
    if (!excludedMembers.empty())
    {
        if (auto checked = CollectExcludedFiles(root, excludedMembers, directories, retiringFiles, blockers); !checked)
        {
            return checked;
        }
    }
    if (!requiredRetirements.empty())
    {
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
    }
    return {};
}

std::expected<void, std::string> RetireRenderAsset(const fs::path& root, const fs::path& key)
{
    if (key.empty() || key.has_root_path() || key != key.lexically_normal() || *key.begin() == "..")
    {
        return std::unexpected("Invalid obsolete asset member: " + PathToUtf8(key));
    }
    // 调用方在发布锁内核对原有归属，再清退文件及其空父目录。remove 不递归删除并发出现的内容。
    std::error_code error;
    if (!fs::is_directory(fs::symlink_status(root, error)) || error)
    {
        return std::unexpected("Invalid obsolete asset root: " + PathToUtf8(root));
    }
    auto path = root;
    for (const auto& component : key)
    {
        path /= component;
        const auto status = fs::symlink_status(path, error);
        if (status.type() == fs::file_type::not_found)
        {
            return {};
        }
        if (error || fs::is_symlink(status))
        {
            return std::unexpected("Cannot retire asset through link: " + PathToUtf8(path));
        }
    }
    if (!fs::is_regular_file(path, error) || !fs::remove(path, error))
    {
        return std::unexpected("Cannot retire asset file: " + PathToUtf8(path));
    }
    for (auto parent = key.parent_path(); !parent.empty(); parent = parent.parent_path())
    {
        path = root / parent;
        if (!fs::is_empty(path, error) || !fs::remove(path, error))
        {
            break;
        }
    }
    if (error && error != std::errc::directory_not_empty)
    {
        return std::unexpected("Cannot retire empty asset directory: " + PathToUtf8(path));
    }
    return {};
}

std::expected<void, std::string> CheckRenderAssetDestination(const fs::path& root, const fs::path& key,
                                                             const fs::path& outputs, const fs::path& candidate,
                                                             std::string_view kind)
{
    if ((kind == "input" && (key.parent_path() != "Input" || candidate.filename() != key.filename())) ||
        (kind == "input-index" && key != "Input/index.json"))
    {
        return std::unexpected("Invalid input deployment member: " + PathToUtf8(key));
    }
    if (!HasCompleteRenderAssetPayload(candidate, kind, outputs))
    {
        if (kind == "input" || kind == "input-index")
        {
            return std::unexpected("Invalid input deployment payload: " + PathToUtf8(key));
        }
        return std::unexpected(
            (kind == "scene" ? "Invalid scene recipe" : "Incomplete Forge " + std::string(kind) + " payload") +
            " for " + PathToUtf8(key));
    }
    std::error_code error;
    const auto destination = root / key;
    const auto physicalRoot = fs::canonical(root, error);
    if (error || fs::is_symlink(root, error))
    {
        return std::unexpected("Cannot resolve compiled asset root");
    }
    const auto physical = fs::weakly_canonical(destination, error);
    const auto relative = physical.lexically_relative(physicalRoot);
    if (error || relative.empty() || *relative.begin() == ".." || fs::is_symlink(destination, error))
    {
        return std::unexpected("Invalid compiled asset destination: " + PathToUtf8(key));
    }
    const bool exists = fs::exists(destination, error);
    if (error)
    {
        return std::unexpected("Cannot inspect compiled asset destination: " + PathToUtf8(key));
    }
    if (!exists)
    {
        return {};
    }
    std::ifstream claims(outputs);
    for (std::string line; std::getline(claims, line);)
    {
        if (line == PathToUtf8(key, true))
        {
            continue;
        }
        const auto other = root / std::u8string(line.begin(), line.end());
        if (fs::exists(other, error) && fs::equivalent(destination, other, error))
        {
            return std::unexpected("Render asset destination alias: " + line + " / " + PathToUtf8(key));
        }
        if (error)
        {
            return std::unexpected("Cannot resolve render asset destination: " + line);
        }
    }
    if (!claims.eof())
    {
        return std::unexpected("Cannot read render asset output list");
    }
    return {};
}

namespace
{
struct SceneCacheRetirement
{
    fs::path Member;
    std::string Id;
};

bool IsCacheId(std::string_view id)
{
    constexpr std::size_t kHashLength = 64;
    return id.size() == kHashLength && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool IsCacheMember(const fs::path& path)
{
    return !path.empty() && !path.has_root_path() && path != "." && path == path.lexically_normal() &&
           *path.begin() != ".." && !path.filename().empty();
}

std::unexpected<std::string> CacheFailure(const fs::path& path, std::string_view operation, std::error_code error = {})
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
        return CacheFailure(path, "Invalid scene cache file slot", error);
    }
    return true;
}

std::expected<std::vector<SceneCacheRetirement>, std::string> ReadSceneCacheRetirements(const fs::path& plan)
{
    std::ifstream input(plan);
    std::vector<SceneCacheRetirement> members;
    for (std::string line; std::getline(input, line);)
    {
        const auto tab = line.find('\t');
        if (tab == std::string::npos || !IsCacheId(std::string_view(line).substr(tab + 1)))
        {
            return CacheFailure(plan, "Invalid scene cache retirement plan");
        }
        const std::string_view key(line.data(), tab);
        fs::path member{std::u8string(key.begin(), key.end())};
        if (!IsCacheMember(member))
        {
            return CacheFailure(plan, "Invalid scene cache retirement member");
        }
        members.push_back({.Member = std::move(member), .Id = line.substr(tab + 1)});
    }
    if (!input.eof())
    {
        return CacheFailure(plan, "Cannot read scene cache retirement plan");
    }
    return members;
}

enum class CacheUndoKind : std::uint8_t
{
    kRename,
    kRemoveDirectory,
    kCreateDirectory,
};

struct CacheUndo
{
    CacheUndoKind Kind;
    fs::path Path;
    fs::path Destination;
    fs::perms Permissions = fs::perms::unknown;
};

class SceneCacheMoves final
{
public:
    explicit SceneCacheMoves(fs::path backupRoot)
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
            return CacheFailure(destination, "Scene cache destination is already occupied");
        }
        std::error_code error;
        fs::rename(source, destination, error);
        if (error)
        {
            return CacheFailure(source, "Cannot move scene cache file", error);
        }
        Changes.push_back({.Kind = CacheUndoKind::kRename, .Path = destination, .Destination = source});
        return {};
    }

    Outcome Backup(const fs::path& path, bool required = false)
    {
        const auto exists = IsRegularOrMissing(path);
        if (!exists)
        {
            return std::unexpected(exists.error());
        }
        if (!*exists)
        {
            return required ? Outcome{CacheFailure(path, "Owned asset required for retirement disappeared")}
                            : Outcome{};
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
                return CacheFailure(directory, "Cannot inspect retired scene directory", error);
            }
            if (!empty)
            {
                break;
            }
            const auto permissions = fs::status(directory, error).permissions();
            if (error || !fs::remove(directory, error))
            {
                return CacheFailure(directory, "Cannot remove retired scene directory", error);
            }
            Changes.push_back({
                .Kind = CacheUndoKind::kCreateDirectory,
                .Path = directory,
                .Destination = {},
                .Permissions = permissions,
            });
        }
        return {};
    }

    Outcome CreateParents(const fs::path& path, const fs::path& root)
    {
        auto directory = root;
        for (const auto& part : path.lexically_relative(root).parent_path())
        {
            directory /= part;
            std::error_code error;
            const auto status = fs::symlink_status(directory, error);
            if (status.type() == fs::file_type::not_found && fs::create_directory(directory, error))
            {
                Changes.push_back({.Kind = CacheUndoKind::kRemoveDirectory, .Path = directory, .Destination = {}});
            }
            else if (!fs::is_directory(status) || error)
            {
                return CacheFailure(directory, "Cannot create scene cache directory", error);
            }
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
            case CacheUndoKind::kRename:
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
            case CacheUndoKind::kRemoveDirectory:
                fs::remove(change.Path, error);
                break;
            case CacheUndoKind::kCreateDirectory:
                if (fs::create_directory(change.Path, error))
                {
                    fs::permissions(change.Path, change.Permissions, error);
                }
                break;
            }
            if (error)
            {
                failures += "\n" + CacheFailure(change.Path, "Cannot restore scene cache", error).error();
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
    std::vector<CacheUndo> Changes;
};

struct SceneCacheFile
{
    fs::path Candidate;
    fs::path Destination;
};

Outcome RetireOwnedAssetSet(const fs::path& root, const Members& members, SceneCacheMoves& moves)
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
                return CacheFailure(path, "Obsolete asset does not match its planned path", error);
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
        if (auto backedUp = moves.Backup(path, true); !backedUp)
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

Outcome ApplyOwnedAssetMoves(const fs::path& backup, const auto& apply, bool retainBackups = false)
{
    std::error_code error;
    if (!fs::create_directory(backup, error))
    {
        return CacheFailure(backup, "Cannot prepare asset rollback directory", error);
    }
    SceneCacheMoves moves(backup);
    auto result = apply(moves);
    if (!result)
    {
        if (auto restored = moves.Rollback(); !restored)
        {
            return std::unexpected(std::move(result).error() + std::move(restored).error());
        }
    }
    if (!result || !retainBackups)
    {
        moves.DiscardBackups();
    }
    return result;
}

Outcome FinishOwnedAssetMoves(const RenderAssetRetirementSet& retirement, const Members& copies, const Members& records)
{
    if (retirement.Mode != "commit" && retirement.Mode != "restore")
    {
        return CacheFailure(retirement.Backup, "Invalid package resource retirement mode");
    }
    std::error_code error;
    if (!fs::is_directory(fs::symlink_status(retirement.Backup, error)) || error)
    {
        return CacheFailure(retirement.Backup, "Cannot open package resource backup", error);
    }

    SceneCacheMoves moves(retirement.Backup);
    std::size_t index = 0;
    for (const auto& [root, members] : {std::pair{&retirement.Root, &copies}, std::pair{&retirement.Owned, &records}})
    {
        for (const auto& member : *members)
        {
            const auto backup = retirement.Backup / std::to_string(index++);
            if (retirement.Mode == "commit")
            {
                if (fs::is_regular_file(fs::symlink_status(backup, error)) && !error)
                {
                    fs::remove(backup, error);
                }
                continue;
            }
            const auto target = *root / member;
            const auto saved = IsRegularOrMissing(backup);
            auto restored = saved && *saved ? moves.CreateParents(target, *root)
                                            : Outcome{CacheFailure(backup, "Package resource backup unavailable")};
            if (restored)
            {
                restored = moves.Move(backup, target);
            }
            if (!restored)
            {
                if (auto rollback = moves.Rollback(); !rollback)
                {
                    return std::unexpected(std::move(restored).error() + std::move(rollback).error());
                }
                return restored;
            }
        }
    }
    fs::remove(retirement.Backup, error);
    return {};
}

Outcome CheckFileSlots(std::span<const SceneCacheFile> files)
{
    for (const auto& file : files)
    {
        const auto exists = IsRegularOrMissing(file.Candidate);
        if (!exists || !*exists)
        {
            return CacheFailure(file.Candidate, "Scene cache candidate unavailable");
        }
        if (auto slot = IsRegularOrMissing(file.Destination); !slot)
        {
            return std::unexpected(std::move(slot).error());
        }
    }
    return {};
}

Outcome PublishPreparedScene(const SceneAssetCache& cache, const fs::path& candidate,
                             std::span<const SceneCacheFile> files, std::span<const SceneCacheRetirement> retired,
                             SceneCacheMoves& moves)
{
    for (const auto& member : retired)
    {
        const auto path = cache.Root / member.Member;
        if (auto backedUp = moves.Backup(path); !backedUp)
        {
            return backedUp;
        }
        if (auto backedUp = moves.Backup(cache.State / (member.Id + ".owner")); !backedUp)
        {
            return backedUp;
        }
        if (auto pruned = moves.PruneParents(path, cache.Root); !pruned)
        {
            return pruned;
        }
    }

    const auto output = cache.Root / cache.Member;
    if (auto directories = moves.CreateParents(output, cache.Root); !directories)
    {
        return directories;
    }
    if (auto checked =
            CheckRenderAssetDestination(cache.Root, cache.Member, cache.State / "Outputs.txt", candidate, "scene");
        !checked)
    {
        return checked;
    }
    if (auto backedUp = moves.Backup(output); !backedUp)
    {
        return backedUp;
    }
    for (const auto& file : files)
    {
        if (auto backedUp = moves.Backup(file.Destination); !backedUp)
        {
            return backedUp;
        }
        if (auto published = moves.Move(file.Candidate, file.Destination); !published)
        {
            return published;
        }
    }
    return moves.Move(candidate, output);
}
} // namespace

std::expected<void, std::string> PublishSceneAssetCache(const SceneAssetCache& cache)
{
    if (!IsCacheMember(cache.Member) || !IsCacheId(cache.Id))
    {
        return CacheFailure(cache.Member, "Invalid scene cache publish request");
    }
    const auto work = cache.State / "Scene" / cache.Id;
    const auto candidate = work / "scene.recipe";
    if (!HasCompleteRenderAssetPayload(candidate, "scene"))
    {
        return CacheFailure(candidate, "Invalid scene recipe candidate");
    }

    const std::array<SceneCacheFile, 3> files{
        SceneCacheFile{.Candidate = work / "scene.d", .Destination = cache.State / (cache.Id + ".d")},
        SceneCacheFile{.Candidate = work / "scene.owner", .Destination = cache.State / (cache.Id + ".owner")},
        SceneCacheFile{.Candidate = work / "scene.stamp", .Destination = cache.State / (cache.Id + ".stamp")},
    };
    if (auto slots = CheckFileSlots(files); !slots)
    {
        return slots;
    }
    const auto retired = ReadSceneCacheRetirements(work / "RetirePlan.txt");
    if (!retired)
    {
        return std::unexpected(retired.error());
    }
    // 所有输出使用可逆重命名。发布 Recipe 是最后一步，失败时恢复旧文件与记录。
    return ApplyOwnedAssetMoves(work / "Rollback", [&](SceneCacheMoves& moves)
                                { return PublishPreparedScene(cache, candidate, files, *retired, moves); });
}

std::expected<void, std::string> RetireRenderAssetSet(const RenderAssetRetirementSet& retirement)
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
            return CacheFailure(root, "Invalid obsolete asset root", error);
        }
    }
    if (retirement.Mode != "prepare")
    {
        return FinishOwnedAssetMoves(retirement, *copies, *records);
    }
    return ApplyOwnedAssetMoves(
        retirement.Backup,
        [&](SceneCacheMoves& moves) -> Outcome
        {
            if (auto result = RetireOwnedAssetSet(retirement.Root, *copies, moves); !result)
            {
                return result;
            }
            return RetireOwnedAssetSet(retirement.Owned, *records, moves);
        },
        true);
}
} // namespace pg::build
