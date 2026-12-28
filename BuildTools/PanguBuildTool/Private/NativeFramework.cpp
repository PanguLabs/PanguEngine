#include "NativeFramework.h"

#include "DeploymentManifest.h"
#include "NativeFrameworkJson.h"
#include "PathEncoding.h"
#include "StageDirectory.h"

#include <Deployment/Catalog.h>
#include <Deployment/MemberPath.h>
#include <DerivedDataKey.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include "AssetFileSystem.h"
#include <Deployment/FileSource.h>
#include <array>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using deployment::MemberKey;
using Json = nlohmann::json;

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string_view key, std::string reason, const fs::path& path = {})
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = path,
        .Key = std::string{key},
        .Reason = std::move(reason),
    });
}

[[nodiscard]] fs::path Utf8Path(std::string_view value) { return fs::path{std::u8string{value.begin(), value.end()}}; }
[[nodiscard]] std::string PathName(const fs::path& path) { return plugin::PathToUtf8(path, true); }

[[nodiscard]] bool FrameworkName(std::string_view name)
{
    return name.ends_with(".framework") && !name.contains('/') && MemberKey(name).has_value();
}

[[nodiscard]] bool LinkTarget(std::string_view target)
{
    if (target.empty() || target.starts_with('/') || target.ends_with('/') || target.contains("//") ||
        target.contains('\\') || target.contains('\0') || !asset::detail::IsValidUtf8(target) ||
        !deployment::CheckDeploymentBound(deployment::DeploymentBound::kStringBytes, target.size(), "link"))
    {
        return false;
    }
    const auto path = Utf8Path(target);
    return !path.has_root_path() &&
           std::ranges::all_of(
               path, [](const fs::path& part)
               { return part == "." || part == ".." || asset::detail::IsPortableAssetComponent(part); });
}

[[nodiscard]] bool BoundedMembers(std::size_t size)
{
    return deployment::CheckDeploymentBound(deployment::DeploymentBound::kRecords, size, "framework").has_value();
}

[[nodiscard]] ddc::Result<void> CheckLayout(const NativeFrameworkLayout& framework,
                                            std::span<const std::string_view> files)
{
    if (!FrameworkName(framework.Path) || files.empty() ||
        !BoundedMembers(files.size() + framework.Directories.size() + framework.Links.size()) ||
        !std::ranges::is_sorted(framework.Directories) || !std::ranges::is_sorted(framework.Executables) ||
        !std::ranges::is_sorted(framework.Links, {}, &NativeFrameworkLink::Path))
    {
        return Fail(framework.Path, "原生 Framework 布局、顺序或成员数量无效");
    }
    const std::set<std::string_view> directories{framework.Directories.begin(), framework.Directories.end()};
    std::set<std::string> keys;
    const auto add = [&](std::string_view path)
    {
        const auto key = MemberKey(path);
        const auto parent = path.find_last_of('/');
        return key && (parent == std::string_view::npos || directories.contains(path.substr(0, parent))) &&
               keys.insert(*key).second;
    };
    if (!std::ranges::all_of(framework.Directories, add) || !std::ranges::all_of(files, add) ||
        !std::ranges::all_of(framework.Links, [&](const NativeFrameworkLink& link)
                             { return add(link.Path) && LinkTarget(link.Target); }) ||
        std::ranges::adjacent_find(framework.Executables) != framework.Executables.end() ||
        !std::ranges::all_of(framework.Executables,
                             [&](std::string_view file) { return std::ranges::binary_search(files, file); }))
    {
        return Fail(framework.Path, "原生 Framework 含冲突路径、无效的相对链接或文件权限记录");
    }
    return {};
}

[[nodiscard]] bool Strings(const Json& value)
{
    return value.is_array() && BoundedMembers(value.size()) && std::ranges::all_of(value, &Json::is_string);
}

#ifndef _WIN32
namespace assets = asset_tools::detail;

[[nodiscard]] ddc::Result<assets::Directory> BorrowDirectory(const StageDirectory& directory)
{
    const auto original = deployment::BorrowFileDirectory(directory.Reader());
    const auto native = original ? fcntl(*original, F_DUPFD_CLOEXEC, 0) : -1;
    if (native < 0)
    {
        return Fail("framework", "无法固定原生 Framework 目录", directory.Path());
    }
    assets::AssetFile file{native};
    const auto identity = file.Identity();
    if (!identity)
    {
        return Fail("framework", identity.error().message(), directory.Path());
    }
    return std::make_shared<const assets::AssetDirectory>(
        assets::AssetDirectory{.File = std::move(file), .Identity = *identity});
}

[[nodiscard]] ddc::Result<std::string> ReadLink(int parent, const fs::path& name, const fs::path& path)
{
    std::array<char, 4096> bytes{};
    const auto length = readlinkat(parent, name.c_str(), bytes.data(), bytes.size());
    if (length < 0 || std::cmp_greater_equal(length, bytes.size()))
    {
        return Fail("framework.links", "原生 Framework 符号链接在读取期间发生变化", path);
    }
    return std::string{bytes.data(), static_cast<std::size_t>(length)};
}

[[nodiscard]] ddc::Result<void> AddNativeLink(const StageDirectory& root, const StageDirectory& parent,
                                              const assets::Directory& rootHandle, const fs::path& name,
                                              const std::string& relative, NativeFrameworkLayout& layout)
{
    const auto handle = deployment::BorrowFileDirectory(parent.Reader());
    if (!handle)
    {
        return Fail(relative, "无法固定符号链接的父目录", parent.Path());
    }
    auto target = ReadLink(*handle, name, parent.Path() / name);
    if (!target || !LinkTarget(*target))
    {
        return Fail(relative, "原生 Framework 需要合法的包内相对链接", parent.Path());
    }
    // 复用固定挂载根的解析器检查链、目标类型及物理边界。此能力仅用于原生树。
    const auto resolved = assets::ResolveEntry(rootHandle, rootHandle, root.Path(), Utf8Path(relative), relative,
                                               relative, false, assets::ParentTraversal::kWithinMount);
    if (!resolved || (resolved->Kind != assets::EntryKind::kDirectory && resolved->Kind != assets::EntryKind::kFile))
    {
        return Fail(relative, "原生 Framework 符号链接必须解析到同一包内的文件或目录", root.Path());
    }
    const auto current = ReadLink(*handle, name, parent.Path() / name);
    if (!current || *current != *target)
    {
        return Fail(relative, "原生 Framework 符号链接在验证期间发生变化", parent.Path());
    }
    layout.Links.push_back({.Path = relative, .Target = std::move(*target)});
    return {};
}
#endif
} // namespace

std::string_view FrameworkMember(std::string_view path, std::string_view framework)
{
    if (!path.starts_with(framework))
    {
        return {};
    }
    const auto suffix = path.substr(framework.size());
    return suffix.starts_with('/') ? suffix.substr(1) : std::string_view{};
}

ddc::Result<void> CheckNativeFrameworks(std::span<const NativeFrameworkLayout> frameworks,
                                        std::span<const DeploymentMember> members)
{
    if (!BoundedMembers(frameworks.size()) || !std::ranges::is_sorted(frameworks, {}, &NativeFrameworkLayout::Path))
    {
        return Fail("nativeFrameworks", "原生 Framework 清单无序或过大");
    }
    std::map<std::string, const NativeFrameworkLayout*, std::less<>> roots;
    for (const auto& framework : frameworks)
    {
        auto key = MemberKey(framework.Path);
        if (!key || !FrameworkName(framework.Path) || !roots.emplace(std::move(*key), &framework).second)
        {
            return Fail(framework.Path, "原生 Framework 目标名称无效或重复");
        }
    }
    if (roots.empty())
    {
        return {};
    }
    std::map<std::string_view, std::vector<std::string_view>, std::less<>> files;
    for (const auto& member : members)
    {
        const auto path = std::string_view{member.Path};
        const auto first = MemberKey(path.substr(0, path.find('/')));
        const auto framework = first ? roots.find(*first) : roots.end();
        if (framework == roots.end())
        {
            continue;
        }
        const auto relative = FrameworkMember(path, framework->second->Path);
        if (relative.empty() || member.Category != MemberCategory::kSupportLibrary || !member.Native)
        {
            return Fail(path, "原生 Framework 只能包含同一拼写下的原生支持文件");
        }
        files.try_emplace(framework->second->Path).first->second.push_back(relative);
    }
    for (const auto& framework : frameworks)
    {
        const auto found = files.find(framework.Path);
        const auto regular = found == files.end() ? std::span<const std::string_view>{}
                                                  : std::span<const std::string_view>{found->second};
        if (const auto layout = CheckLayout(framework, regular); !layout)
        {
            return layout;
        }
    }
    return {};
}

const NativeFrameworkLayout* FindNativeFramework(std::span<const NativeFrameworkLayout> frameworks,
                                                 std::string_view member)
{
    const auto slash = member.find('/');
    if (slash == std::string_view::npos)
    {
        return nullptr;
    }
    const auto root = member.substr(0, slash);
    const auto found = std::ranges::lower_bound(frameworks, root, {}, &NativeFrameworkLayout::Path);
    return found != frameworks.end() && found->Path == root ? &*found : nullptr;
}

Json NativeFrameworkDocument(std::span<const NativeFrameworkLayout> frameworks)
{
    auto result = Json::array();
    for (const auto& framework : frameworks)
    {
        auto links = Json::array();
        for (const auto& link : framework.Links)
        {
            links.push_back(Json::array({link.Path, link.Target}));
        }
        result.push_back({
            {"path", framework.Path},
            {"directories", framework.Directories},
            {"links", std::move(links)},
            {"executables", framework.Executables},
        });
    }
    return result;
}

ddc::Result<std::vector<NativeFrameworkLayout>> ReadNativeFrameworkDocument(const Json& value)
{
    if (!value.is_array() || !BoundedMembers(value.size()))
    {
        return Fail("nativeFrameworks", "需要有界的原生 Framework 清单");
    }
    std::vector<NativeFrameworkLayout> result;
    for (const auto& row : value)
    {
        if (!row.is_object() || row.size() != 4 || !row.contains("path") || !row.at("path").is_string() ||
            !row.contains("directories") || !Strings(row.at("directories")) || !row.contains("executables") ||
            !Strings(row.at("executables")) || !row.contains("links") || !row.at("links").is_array() ||
            !BoundedMembers(row.at("links").size()))
        {
            return Fail("nativeFrameworks", "原生 Framework 清单结构无效");
        }
        NativeFrameworkLayout framework{
            .Path = row.at("path").get<std::string>(),
            .Directories = row.at("directories").get<std::vector<std::string>>(),
            .Executables = row.at("executables").get<std::vector<std::string>>(),
        };
        for (const auto& link : row.at("links"))
        {
            if (link.size() != 2 || !Strings(link))
            {
                return Fail("nativeFrameworks.links", "需要链接路径和目标");
            }
            framework.Links.push_back({.Path = link.at(0).get<std::string>(), .Target = link.at(1).get<std::string>()});
        }
        result.push_back(std::move(framework));
    }
    return result;
}

ddc::Result<NativeFrameworkSnapshot> ScanNativeFramework(const StageDirectory& directory, std::string_view name)
{
#ifdef _WIN32
    return Fail(name, "当前宿主不支持发布原生 Framework", directory.Path());
#else
    const auto root = BorrowDirectory(directory);
    if (!root || !FrameworkName(name))
    {
        return Fail(name, "无法固定原生 Framework 根或目标名称无效", directory.Path());
    }
    auto result = NativeFrameworkSnapshot{.Layout = {.Path = std::string{name}}};
    // 每轮仅保留相对目录名，打开当前固定目录进行成员枚举。
    std::vector<std::string> pending{""};
    for (std::size_t index = 0; index < pending.size(); ++index)
    {
        const auto relativeRoot = pending.at(index);
        const auto current =
            relativeRoot.empty() ? ddc::Result<StageDirectory>{directory} : directory.Bind(relativeRoot);
        if (!current)
        {
            return std::unexpected(current.error());
        }
        const auto handle = BorrowDirectory(*current);
        if (!handle)
        {
            return std::unexpected(handle.error());
        }
        const auto entries = assets::ListDirectory(**handle);
        if (entries.Error)
        {
            return Fail(name, entries.Error.message(), current->Path());
        }
        for (const auto& entry : entries.Entries)
        {
            const auto path = PathName(Utf8Path(relativeRoot) / entry.Name);
            if (!MemberKey(path) || !BoundedMembers(result.Files.size() + pending.size() + result.Layout.Links.size()))
            {
                return Fail(path, "原生 Framework 成员名无效或数量过大", current->Path());
            }
            if (entry.Kind == assets::EntryKind::kDirectory)
            {
                pending.push_back(path);
                result.Layout.Directories.push_back(path);
            }
            else if (entry.Kind == assets::EntryKind::kFile)
            {
                struct stat state{};
                if (fstatat((*handle)->File.Native(), entry.Name.c_str(), &state, AT_SYMLINK_NOFOLLOW) != 0 ||
                    !S_ISREG(state.st_mode))
                {
                    return Fail(path, "原生 Framework 普通文件类型在枚举期间改变", current->Path());
                }
                constexpr mode_t kExecutable = S_IXUSR | S_IXGRP | S_IXOTH;
                if ((state.st_mode & kExecutable) != 0)
                {
                    result.Layout.Executables.push_back(path);
                }
                result.Files.push_back(path);
            }
            else if (entry.Kind == assets::EntryKind::kLink)
            {
                if (const auto link = AddNativeLink(directory, *current, *root, entry.Name, path, result.Layout); !link)
                {
                    return std::unexpected(link.error());
                }
            }
            else
            {
                return Fail(path, "原生 Framework 含不支持的文件类型", current->Path());
            }
        }
    }
    std::ranges::sort(result.Files);
    std::ranges::sort(result.Layout.Directories);
    std::ranges::sort(result.Layout.Executables);
    std::ranges::sort(result.Layout.Links, {}, &NativeFrameworkLink::Path);
    const std::vector<std::string_view> files{result.Files.begin(), result.Files.end()};
    if (const auto checked = CheckLayout(result.Layout, files); !checked)
    {
        return std::unexpected(checked.error());
    }
    return result;
#endif
}

ddc::Result<void> InstallNativeFrameworkLayout(const StageDirectory& directory, const NativeFrameworkLayout& framework)
{
#ifdef _WIN32
    return Fail(framework.Path, "当前宿主不支持发布原生 Framework", directory.Path());
#else
    for (const auto& folder : framework.Directories)
    {
        if (const auto created = directory.Bind(folder, StageDirectoryMode::kCreateParents); !created)
        {
            return std::unexpected(created.error());
        }
    }
    for (const auto& link : framework.Links)
    {
        const auto path = Utf8Path(link.Path);
        const auto parent = path.has_parent_path() ? directory.Bind(PathName(path.parent_path()))
                                                   : ddc::Result<StageDirectory>{directory};
        if (!parent)
        {
            return std::unexpected(parent.error());
        }
        const auto handle = deployment::BorrowFileDirectory(parent->Reader());
        if (!handle || symlinkat(link.Target.c_str(), *handle, path.filename().c_str()) != 0 || fsync(*handle) != 0)
        {
            return Fail(link.Path, "无法独占建立或同步原生 Framework 符号链接", parent->Path());
        }
    }
    return {};
#endif
}
} // namespace pg::build
