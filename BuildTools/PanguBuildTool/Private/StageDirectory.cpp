#include "StageDirectory.h"

#include "AssetFileSystem.h"
#include "PathEncoding.h"

#include <Deployment/Catalog.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <fileapi.h>
#include <handleapi.h>
#include <minwindef.h>
#include <processthreadsapi.h>
#include <winbase.h>
#include <winnt.h>
#include <winternl.h>
#else
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

#ifdef _WIN32
// SDK 的用户态头未公开 FileRenameInformation。原生接口使用 32 位信息类。
extern "C" NTSYSAPI NTSTATUS NTAPI NtSetInformationFile(HANDLE file, PIO_STATUS_BLOCK status, PVOID information,
                                                        ULONG size, ULONG informationClass);
#endif

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
namespace assets = asset_tools::detail;
namespace file = deployment;
using Native = file::NativeDirectoryHandle;

[[nodiscard]] std::unexpected<ddc::Error> Fail(const fs::path& path, std::string reason)
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = path,
        .Reason = std::move(reason),
        .Code = ddc::ErrorCode::kIo,
    });
}

[[nodiscard]] fs::path Utf8Path(std::string_view value) { return fs::path{std::u8string{value.begin(), value.end()}}; }
[[nodiscard]] std::string Name(const fs::path& path) { return plugin::PathToUtf8(path, true); }

[[nodiscard]] bool ValidName(std::string_view name)
{
    if (name.empty() || name.starts_with('/') || name.ends_with('/') || name.contains("//") || name.contains('\\') ||
        !file::CheckDeploymentBound(file::DeploymentBound::kStringBytes, name.size(), "path") ||
        !asset::detail::IsValidUtf8(name))
    {
        return false;
    }
    const auto path = Utf8Path(name);
    return !path.has_root_path() && std::ranges::all_of(path, asset::detail::IsPortableAssetComponent);
}

#ifdef _WIN32
[[nodiscard]] fs::path ExtendedPath(fs::path path)
{
    const auto& name = path.make_preferred().native();
    if (name.starts_with(LR"(\\?\)"))
    {
        return path;
    }
    return name.starts_with(LR"(\\)") ? fs::path{LR"(\\?\UNC\)" + name.substr(2)} : fs::path{LR"(\\?\)" + name};
}

[[nodiscard]] std::expected<Native, std::error_code>
OpenRelative(Native directory, const fs::path& name, ACCESS_MASK access, ULONG mode, ULONG flags, ULONG share)
{
    auto spelling = name.native();
    const auto bytes = spelling.size() * sizeof(wchar_t);
    if (bytes > std::numeric_limits<USHORT>::max())
    {
        return std::unexpected(std::make_error_code(std::errc::filename_too_long));
    }
    const auto size = static_cast<USHORT>(bytes);
    UNICODE_STRING ntName{.Length = size, .MaximumLength = size, .Buffer = spelling.data()};
    OBJECT_ATTRIBUTES attributes{
        .Length = sizeof(attributes),
        .RootDirectory = directory,
        .ObjectName = &ntName,
        .Attributes = OBJ_CASE_INSENSITIVE,
    };
    IO_STATUS_BLOCK result{};
    Native handle = nullptr;
    const auto status = NtCreateFile(&handle, access, &attributes, &result, nullptr, FILE_ATTRIBUTE_NORMAL, share, mode,
                                     flags | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (status < 0)
    {
        return std::unexpected(
            std::error_code(static_cast<int>(RtlNtStatusToDosError(status)), std::system_category()));
    }
    return handle;
}

[[nodiscard]] ddc::Result<assets::AssetFile> OpenWindowsRoot(const fs::path& path)
{
    const auto native = ExtendedPath(path);
    constexpr DWORD kAccess = FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
    constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE;
    constexpr DWORD kFlags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    auto* const handle = CreateFileW(native.c_str(), kAccess, kShare, nullptr, OPEN_EXISTING, kFlags, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return Fail(path, "无法打开规范部署目录");
    }
    assets::AssetFile directory{handle};
    const auto needed = GetFinalPathNameByHandleW(directory.Native(), nullptr, 0, FILE_NAME_NORMALIZED);
    std::wstring resolved(needed, L'\0');
    const auto length = GetFinalPathNameByHandleW(directory.Native(), resolved.data(), needed, FILE_NAME_NORMALIZED);
    if (length == 0 || length >= needed || std::wstring_view{resolved}.substr(0, length) != native.native())
    {
        return Fail(path, "部署目录的规范路径与请求不一致");
    }
    return directory;
}
#endif

[[nodiscard]] bool MakeDirectory(Native parent, const fs::path& name, bool exclusive)
{
#ifdef _WIN32
    const auto child =
        OpenRelative(parent, name, FILE_READ_ATTRIBUTES | SYNCHRONIZE, exclusive ? FILE_CREATE : FILE_OPEN_IF,
                     FILE_DIRECTORY_FILE, FILE_SHARE_READ | FILE_SHARE_WRITE);
    return child && CloseHandle(*child) != 0;
#else
    if (mkdirat(parent, name.c_str(), S_IRWXU | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH) != 0)
    {
        return !exclusive && errno == EEXIST;
    }
    return fsync(parent) == 0;
#endif
}

[[nodiscard]] bool WriteFile(Native parent, const fs::path& name, std::span<const std::byte> bytes, bool executable,
                             const std::function<bool()>& afterPrefix)
{
#ifdef _WIN32
    static_cast<void>(executable);
    const auto opened =
        OpenRelative(parent, name, FILE_WRITE_DATA | SYNCHRONIZE, FILE_CREATE, FILE_NON_DIRECTORY_FILE, 0);
    if (!opened)
    {
        return false;
    }
    auto* const handle = *opened;
#else
    constexpr auto kRead = S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH;
    constexpr auto kExecute = S_IXUSR | S_IXGRP | S_IXOTH;
    const auto handle = openat(parent, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                               executable ? kRead | kExecute : kRead);
    if (handle < 0)
    {
        return false;
    }
#endif
    constexpr std::size_t kWriteChunk = std::size_t{1024} * 1024U;
    auto pending = static_cast<bool>(afterPrefix) && !bytes.empty();
    bool proceed = true;
    while (!bytes.empty())
    {
        const auto chunkSize = pending ? std::max(std::size_t{1}, bytes.size() / 2) : bytes.size();
        const auto chunk = bytes.first(std::min(chunkSize, kWriteChunk));
#ifdef _WIN32
        DWORD count{};
        if (::WriteFile(handle, chunk.data(), static_cast<DWORD>(chunk.size()), &count, nullptr) == 0 || count == 0)
#else
        const auto count = write(handle, chunk.data(), chunk.size());
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
#endif
        {
            break;
        }
        bytes = bytes.subspan(static_cast<std::size_t>(count));
        if (std::exchange(pending, false) && !afterPrefix())
        {
            proceed = false;
            break;
        }
    }
#ifdef _WIN32
    const bool synced = proceed && bytes.empty() && FlushFileBuffers(handle) != 0;
    return CloseHandle(handle) != 0 && synced;
#else
    const bool synced = proceed && bytes.empty() && fsync(handle) == 0;
    return close(handle) == 0 && synced && fsync(parent) == 0;
#endif
}

[[nodiscard]] std::optional<StageRenameResult> RenameMember(Native parent, const fs::path& from, Native destination,
                                                            const fs::path& to, StageMember kind, StageRenameMode mode)
{
#ifdef _WIN32
    const auto opened = OpenRelative(parent, from, FILE_READ_ATTRIBUTES | DELETE | SYNCHRONIZE, FILE_OPEN,
                                     kind == StageMember::kDirectory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    if (!opened)
    {
        return std::nullopt;
    }
    auto* const handle = *opened;
    BY_HANDLE_FILE_INFORMATION info{};
    bool renamed{};
    if (GetFileInformationByHandle(handle, &info) != 0 &&
        (kind == StageMember::kDirectory || info.nNumberOfLinks == 1) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
    {
        const auto& name = to.native();
        constexpr auto kNameOffset = offsetof(FILE_RENAME_INFO, FileName);
        const auto bytes = kNameOffset + ((name.size() + 1) * sizeof(wchar_t));
        // Win32 接收对齐的变长结构。先复制固定头，再附加 UTF-16 目标名称。
        std::vector<std::max_align_t> storage((bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
        FILE_RENAME_INFO rename{};
        rename.RootDirectory = parent == destination ? nullptr : destination;
        // 替换模式允许仍持有旧入口句柄的读者完成读取。
        constexpr DWORD kReplaceExisting = 1;
        constexpr DWORD kPosixSemantics = 2;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
        rename.Flags = mode == StageRenameMode::kReplace ? kReplaceExisting | kPosixSemantics : 0;
        rename.FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
        const auto buffer = std::as_writable_bytes(std::span{storage});
        std::ranges::copy(std::as_bytes(std::span{&rename, 1}).first(kNameOffset), buffer.begin());
        std::ranges::copy(std::as_bytes(std::span{name.c_str(), name.size() + 1}), buffer.subspan(kNameOffset).begin());
        constexpr ULONG kFileRenameInformation = 10;
        constexpr ULONG kFileRenameInformationEx = 65;
        IO_STATUS_BLOCK result{};
        renamed = NtSetInformationFile(handle, &result, buffer.data(), static_cast<ULONG>(bytes),
                                       mode == StageRenameMode::kReplace ? kFileRenameInformationEx
                                                                         : kFileRenameInformation) >= 0;
    }
    const bool closed = CloseHandle(handle) != 0;
    return renamed ? std::optional{StageRenameResult{.Durable = closed}} : std::nullopt;
#else
    struct stat state{};
    if (fstatat(parent, from.c_str(), &state, AT_SYMLINK_NOFOLLOW) != 0 ||
        (kind == StageMember::kDirectory ? !S_ISDIR(state.st_mode) : !S_ISREG(state.st_mode) || state.st_nlink != 1))
    {
        return std::nullopt;
    }
    const auto sync = [&] { return fsync(destination) == 0 && (destination == parent || fsync(parent) == 0); };
    if (mode == StageRenameMode::kReplace)
    {
        return renameat(parent, from.c_str(), destination, to.c_str()) == 0
                   ? std::optional{StageRenameResult{.Durable = sync()}}
                   : std::nullopt;
    }
#if defined(__APPLE__)
    const auto moved = renameatx_np(parent, from.c_str(), destination, to.c_str(), RENAME_EXCL);
#else
    const auto moved = syscall(SYS_renameat2, parent, from.c_str(), destination, to.c_str(), RENAME_NOREPLACE);
#endif
    if (moved != 0)
    {
        return std::nullopt;
    }
    return StageRenameResult{.Durable = sync()};
#endif
}

[[nodiscard]] ddc::Result<assets::AssetFile> DuplicateDirectory(const StageDirectory& directory)
{
    const auto original = file::BorrowFileDirectory(directory.Reader());
    if (!original)
    {
        return Fail(directory.Path(), "部署读取器缺少目录句柄");
    }
#ifdef _WIN32
    Native native = nullptr;
    if (DuplicateHandle(GetCurrentProcess(), *original, GetCurrentProcess(), &native, 0, FALSE,
                        DUPLICATE_SAME_ACCESS) == 0)
    {
        return Fail(directory.Path(), "无法复制部署目录句柄");
    }
#else
    const auto native = fcntl(*original, F_DUPFD_CLOEXEC, 0);
    if (native < 0)
    {
        return Fail(directory.Path(), "无法复制部署目录句柄");
    }
#endif
    return assets::AssetFile{native};
}

[[nodiscard]] ddc::Result<assets::DirectoryEntries> List(const StageDirectory& directory)
{
    auto copy = DuplicateDirectory(directory);
    if (!copy)
    {
        return std::unexpected(std::move(copy.error()));
    }
    const assets::AssetDirectory borrowed{.File = std::move(*copy)};
    auto entries = assets::ListDirectory(borrowed);
    if (entries.Error)
    {
        return Fail(directory.Path(), entries.Error.message());
    }
    return entries;
}
} // namespace

StageDirectory::StageDirectory(fs::path path, file::Source source)
    : Location(std::move(path))
    , Source(std::move(source))
{
}

ddc::Result<StageDirectory> StageDirectory::Open(const fs::path& canonical)
{
    if (!canonical.is_absolute() || canonical.lexically_normal() != canonical)
    {
        return Fail(canonical, "部署根需要规范绝对路径");
    }
#ifdef _WIN32
    const auto directory = OpenWindowsRoot(canonical);
    if (!directory)
    {
        return std::unexpected(directory.error());
    }
    auto* const handle = directory->Native();
#else
    const auto directory = assets::OpenRoot(canonical);
    if (!directory)
    {
        return Fail(canonical, directory.error().message());
    }
    const auto handle = (*directory)->File.Native();
#endif
    auto opened = file::OpenFilesFromHandle(handle);
    if (!opened)
    {
        return Fail(canonical, "无法固定部署目录来源");
    }
    return StageDirectory{canonical, std::move(*opened)};
}

ddc::Result<StageDirectory> StageDirectory::FromSource(const fs::path& path, const deployment::Source& source)
{
    if (!file::BorrowFileDirectory(source))
    {
        return Fail(path, "部署需要固定目录来源");
    }
    return StageDirectory{path, source};
}

ddc::Result<StageDirectory> StageDirectory::Bind(std::string_view name, StageDirectoryMode mode) const
{
    if (!ValidName(name))
    {
        return Fail(Location, "部署目录相对路径不规范");
    }
    const auto relative = Utf8Path(name);
    auto current = *this;
    for (auto part = relative.begin(); part != relative.end(); ++part)
    {
        const auto location = current.Location / *part;
        if (mode != StageDirectoryMode::kExisting)
        {
            const bool exclusive = mode == StageDirectoryMode::kCreateExclusive && std::next(part) == relative.end();
            const auto handle = file::BorrowFileDirectory(current.Source);
            if (!handle || !MakeDirectory(*handle, *part, exclusive))
            {
                return Fail(location, "无法创建部署目录");
            }
        }
        auto source = std::move(current.Source).Bind(Name(*part));
        if (!source)
        {
            return Fail(location, "部署子目录的物理归属或拼写不匹配");
        }
        current = StageDirectory{location, std::move(*source)};
    }
    return current;
}

ddc::Result<void> StageDirectory::Write(std::string_view name, std::span<const std::byte> bytes, bool executable,
                                        const std::function<bool()>& afterPrefix) const
{
    if (!ValidName(name))
    {
        return Fail(Location, "部署成员相对路径不规范");
    }
    const auto relative = Utf8Path(name);
    const auto folder = relative.has_parent_path()
                            ? Bind(Name(relative.parent_path()), StageDirectoryMode::kCreateParents)
                            : ddc::Result<StageDirectory>{*this};
    if (!folder)
    {
        return std::unexpected(folder.error());
    }
    const auto handle = file::BorrowFileDirectory(folder->Source);
    if (!handle || !WriteFile(*handle, relative.filename(), bytes, executable, afterPrefix))
    {
        return Fail(Location / relative, "无法独占写入、关闭或同步部署成员");
    }
    return {};
}

ddc::Result<StageRenameResult> StageDirectory::Rename(std::string_view from, std::string_view to,
                                                      StageRenameMode mode) const
{
    return MoveTo(from, *this, to, StageMember::kFile, mode);
}

ddc::Result<StageRenameResult> StageDirectory::MoveTo(std::string_view from, const StageDirectory& destination,
                                                      std::string_view to, StageMember kind, StageRenameMode mode) const
{
    if (!ValidName(from) || !ValidName(to) || from.contains('/') || to.contains('/') ||
        (kind != StageMember::kFile && (kind != StageMember::kDirectory || mode != StageRenameMode::kExclusive)))
    {
        return Fail(Location, "原子改名需要规范成员名称和正确类型");
    }
    const auto handle = file::BorrowFileDirectory(Source);
    const auto target = file::BorrowFileDirectory(destination.Source);
    const auto renamed =
        handle && target ? RenameMember(*handle, Utf8Path(from), *target, Utf8Path(to), kind, mode) : std::nullopt;
    if (!renamed)
    {
        return Fail(destination.Location / Utf8Path(to), "无法同卷原子提交成员");
    }
    return *renamed;
}

ddc::Result<StageMember> StageDirectory::Inspect(std::string_view name) const
{
    if (!ValidName(name) || name.contains('/'))
    {
        return Fail(Location, "部署检查需要同目录下的规范成员名称");
    }
    const auto rows = List(*this);
    if (!rows)
    {
        return std::unexpected(rows.error());
    }
    const auto folded = asset::detail::FoldName(std::string{name});
    auto found = StageMember::kMissing;
    for (const auto& row : rows->Entries)
    {
        const auto actual = Name(row.Name);
        if (asset::detail::FoldName(actual) != folded)
        {
            continue;
        }
        if (name != actual || (row.Kind != assets::EntryKind::kDirectory && row.Kind != assets::EntryKind::kFile))
        {
            return Fail(Location / row.Name, "部署成员拼写或物理类型不匹配");
        }
        found = row.Kind == assets::EntryKind::kDirectory ? StageMember::kDirectory : StageMember::kFile;
    }
    return found;
}

ddc::Result<deployment::PhysicalFileIdentity> StageDirectory::Identity() const
{
    const auto copy = DuplicateDirectory(*this);
    if (!copy)
    {
        return std::unexpected(copy.error());
    }
    const auto identity = copy->Identity();
    if (!identity)
    {
        return Fail(Location, identity.error().message());
    }
    return *identity;
}

ddc::Result<std::vector<std::string>> StageDirectory::RootFiles() const
{
    const auto listed = List(*this);
    if (!listed)
    {
        return std::unexpected(listed.error());
    }
    std::vector<std::string> files;
    for (const auto& entry : listed->Entries)
    {
        if (entry.Kind != assets::EntryKind::kFile)
        {
            return Fail(Location / entry.Name, "部署目录含非普通文件");
        }
        files.push_back(Name(entry.Name));
    }
    return files;
}

ddc::Result<void> StageDirectory::MatchFiles(std::span<const std::string_view> names,
                                             std::span<const std::string_view> requiredDirectories) const
{
    std::set<fs::path> files;
    std::set<fs::path> directories;
    for (const auto name : requiredDirectories)
    {
        if (!ValidName(name))
        {
            return Fail(Location, "载荷清单目录相对路径不规范");
        }
        for (auto path = Utf8Path(name); !path.empty(); path = path.parent_path())
        {
            directories.insert(path);
        }
    }
    for (const auto name : names)
    {
        if (!ValidName(name))
        {
            return Fail(Location, "载荷清单成员相对路径不规范");
        }
        auto path = Utf8Path(name);
        if (!files.insert(path).second)
        {
            return Fail(Location / path, "载荷清单包含重复成员");
        }
        for (path = path.parent_path(); !path.empty(); path = path.parent_path())
        {
            directories.insert(path);
        }
    }
    struct Frame
    {
        StageDirectory Directory;
        std::vector<assets::DiskEntry> Entries;
        std::size_t Next{};
    };
    auto root = List(*this);
    if (!root)
    {
        return std::unexpected(std::move(root.error()));
    }

    // 只持有当前访问路径上的目录句柄，未遍历的兄弟目录保留名称。
    std::vector<Frame> ancestors;
    ancestors.push_back({.Directory = *this, .Entries = std::move(root->Entries)});
    while (!ancestors.empty())
    {
        auto& current = ancestors.back();
        if (current.Next == current.Entries.size())
        {
            ancestors.pop_back();
            continue;
        }
        const auto& entry = current.Entries.at(current.Next++);
        const auto path = current.Directory.Path() / entry.Name;
        const auto relative = path.lexically_relative(Location);
        if (entry.Kind == assets::EntryKind::kDirectory && directories.erase(relative) == 1)
        {
            auto child = current.Directory.Bind(Name(entry.Name));
            if (!child)
            {
                return std::unexpected(std::move(child.error()));
            }
            auto entries = List(*child);
            if (!entries)
            {
                return std::unexpected(std::move(entries.error()));
            }
            ancestors.push_back({.Directory = std::move(*child), .Entries = std::move(entries->Entries)});
        }
        else if (entry.Kind != assets::EntryKind::kFile || files.erase(relative) != 1)
        {
            return Fail(path, "载荷包含清单外的成员、目录或链接");
        }
    }
    if (!files.empty() || !directories.empty())
    {
        return Fail(Location, "实际载荷未完整匹配物理清单");
    }
    return {};
}
} // namespace pg::build
