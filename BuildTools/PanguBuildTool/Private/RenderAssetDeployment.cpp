#include "RenderAssetDeployment.h"
#include "PathEncoding.h"
#include "ProjectManifest.h"

#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using Members = std::set<fs::path>;
using DirectoryEntries = std::map<fs::path, Members>;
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
        if (auto checked = visit(actual, name, part == key.end()); !checked)
        {
            return checked;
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
} // namespace

std::expected<void, std::string> PreflightRenderAssetDeployment(const fs::path& root, const fs::path& outputs,
                                                                const fs::path& verifiedOwners)
{
    const auto desired = ReadMembers(outputs);
    const auto verified = ReadMembers(verifiedOwners);
    if (!desired || !verified)
    {
        return std::unexpected(desired ? verified.error() : desired.error());
    }
    Members owned;
    Members retiring;
    DirectoryEntries directories;
    for (const auto& key : *verified)
    {
        const auto collect = [&](const fs::path& actual, const fs::path&, bool file) -> Outcome
        {
            if (file)
            {
                owned.insert(actual);
            }
            if (!desired->contains(key))
            {
                retiring.insert(actual);
            }
            return {};
        };
        if (auto checked = VisitMember(root, key, directories, collect); !checked)
        {
            return checked;
        }
    }
    project::AssetDirectorySpellings spellings;
    for (const auto& key : *desired)
    {
        if (const auto checked = spellings.AddParents(key); !checked)
        {
            return std::unexpected(PathToUtf8(key) + " " + checked.error());
        }
        const auto inspect = [&](const fs::path& actual, const fs::path& name, bool file) -> Outcome
        {
            std::error_code error;
            if (fs::exists(actual, error))
            {
                if (file && !owned.contains(actual) &&
                    !(fs::is_directory(actual, error) && CanRetireDirectory(actual, retiring)))
                {
                    return std::unexpected("Compiled asset deployment destination occupied: " + PathToUtf8(actual));
                }
                if (!file && (!fs::is_directory(actual, error) ||
                              (actual.filename() != name && !CanRetireDirectory(actual, retiring))))
                {
                    return std::unexpected("Cannot publish asset directory spelling while retaining contents: " +
                                           PathToUtf8(actual) + " for " + PathToUtf8(key));
                }
            }
            return error ? Outcome{std::unexpected("Cannot inspect asset destination: " + PathToUtf8(actual))}
                         : Outcome{};
        };
        if (auto checked = VisitMember(root, key, directories, inspect); !checked)
        {
            return checked;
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
                                                             const fs::path& outputs)
{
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
} // namespace pg::build
