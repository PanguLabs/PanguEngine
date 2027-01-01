#include "AssetFileSystem.h"

#include <AssetIdentity.h>
#include <AssetPath.h>
#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h> // IWYU pragma: keep
#include <bit>
#include <cstring>
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <ioapiset.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <winbase.h>
#include <winerror.h>
#include <winioctl.h>
#include <winnt.h>
#include <winternl.h>
extern "C" NTSYSAPI NTSTATUS NTAPI NtSetInformationFile(HANDLE file, PIO_STATUS_BLOCK status, PVOID information,
                                                        ULONG size, ULONG informationClass);
#else
#include <cerrno>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pg::asset_tools::detail
{
namespace
{
namespace fs = std::filesystem;

struct OpenedChild
{
    EntryKind Kind{};
    AssetFile File;
    fs::path Link;
};

[[nodiscard]] std::error_code LastNativeError()
{
#ifdef _WIN32
    return {static_cast<int>(GetLastError()), std::system_category()};
#else
    return {errno, std::generic_category()};
#endif
}

#ifdef _WIN32
[[nodiscard]] EntryKind KindOf(DWORD attributes)
{
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        return EntryKind::kLink;
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? EntryKind::kDirectory : EntryKind::kFile;
}

[[nodiscard]] std::expected<EntryKind, std::error_code> OpenedKind(const AssetFile& file)
{
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (GetFileInformationByHandleEx(file.Native(), FileAttributeTagInfo, &info, sizeof(info)) == 0)
    {
        return std::unexpected(LastNativeError());
    }
    return KindOf(info.FileAttributes);
}

[[nodiscard]] fs::path DosPath(std::wstring_view path)
{
    if (path.starts_with(LR"(\\?\UNC\)") || path.starts_with(LR"(\??\UNC\)"))
    {
        constexpr std::wstring_view kUncPrefix = LR"(\\?\UNC\)";
        return LR"(\\)" + std::wstring(path.substr(kUncPrefix.size()));
    }
    if (path.starts_with(LR"(\??\)") || path.starts_with(LR"(\\?\)"))
    {
        constexpr std::wstring_view kDevicePrefix = LR"(\??\)";
        path.remove_prefix(kDevicePrefix.size());
    }
    return {path};
}

struct ReparseNames
{
    WORD TargetOffset{};
    WORD TargetLength{};
    WORD DisplayOffset{};
    WORD DisplayLength{};
};

struct ReparseHeader
{
    DWORD Tag{};
    WORD DataLength{};
    WORD Reserved{};
    ReparseNames Names;
};

[[nodiscard]] std::expected<fs::path, std::error_code> ReadLink(const AssetFile& file)
{
    std::array<std::byte, MAXIMUM_REPARSE_DATA_BUFFER_SIZE> buffer{};
    DWORD size = 0;
    if (DeviceIoControl(file.Native(), FSCTL_GET_REPARSE_POINT, nullptr, 0, buffer.data(),
                        static_cast<DWORD>(buffer.size()), &size, nullptr) == 0)
    {
        return std::unexpected(LastNativeError());
    }
    ReparseHeader header{};
    if (size < sizeof(header))
    {
        return std::unexpected(std::make_error_code(std::errc::io_error));
    }
    std::memcpy(&header, buffer.data(), sizeof(header));
    const auto invalid = std::unexpected(std::make_error_code(std::errc::invalid_argument));
    std::size_t namesAt = sizeof(header);
    DWORD flags = 0;
    if (header.Tag == IO_REPARSE_TAG_SYMLINK)
    {
        if (size < namesAt + sizeof(flags))
        {
            return invalid;
        }
        std::memcpy(&flags, std::span(buffer).subspan(namesAt).data(), sizeof(flags));
        namesAt += sizeof(flags);
    }
    else if (header.Tag != IO_REPARSE_TAG_MOUNT_POINT)
    {
        return std::unexpected(std::make_error_code(std::errc::not_supported));
    }
    const auto begin = namesAt + header.Names.TargetOffset;
    const auto length = header.Names.TargetLength;
    if (length == 0 || length % sizeof(wchar_t) != 0 || begin + length > size)
    {
        return invalid;
    }
    std::wstring target(length / sizeof(wchar_t), L'\0');
    std::memcpy(target.data(), std::span(buffer).subspan(begin).data(), length);
    constexpr DWORD kRelativeLink = 1;
    auto path = (flags & kRelativeLink) != 0 ? fs::path(target) : DosPath(target);
    if ((flags & kRelativeLink) == 0 && !path.is_absolute())
    {
        return invalid;
    }
    return path;
}

[[nodiscard]] std::expected<AssetFile, std::error_code>
OpenNamed(const AssetFile& parent, const fs::path& name, ACCESS_MASK access, ULONG mode = FILE_OPEN,
          ULONG share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
{
    auto spelling = name.native();
    if (spelling.size() > USHRT_MAX / sizeof(wchar_t))
    {
        return std::unexpected(std::make_error_code(std::errc::filename_too_long));
    }
    const auto byteCount = static_cast<USHORT>(spelling.size() * sizeof(wchar_t));
    UNICODE_STRING ntName{
        .Length = byteCount,
        .MaximumLength = byteCount,
        .Buffer = spelling.data(),
    };
    OBJECT_ATTRIBUTES attributes{};
    attributes.Length = sizeof(attributes);
    attributes.RootDirectory = parent.Native();
    attributes.ObjectName = &ntName;
    attributes.Attributes = OBJ_CASE_INSENSITIVE;
    IO_STATUS_BLOCK statusBlock{};
    HANDLE handle = nullptr;
    constexpr ULONG kOptions = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT;
    const auto status =
        NtCreateFile(&handle, access, &attributes, &statusBlock, nullptr, 0, share, mode, kOptions, nullptr, 0);
    if (status < 0)
    {
        return std::unexpected(
            std::error_code(static_cast<int>(RtlNtStatusToDosError(status)), std::system_category()));
    }
    return AssetFile(handle);
}

[[nodiscard]] std::expected<OpenedChild, std::error_code> OpenChild(const AssetFile& parent, const fs::path& name,
                                                                    bool readFile)
{
    constexpr ACCESS_MASK kInspect = FILE_READ_ATTRIBUTES | SYNCHRONIZE;
    auto file = OpenNamed(parent, name, readFile ? FILE_GENERIC_READ : kInspect);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    const auto kind = OpenedKind(*file);
    if (!kind)
    {
        return std::unexpected(kind.error());
    }
    if (*kind == EntryKind::kLink)
    {
        auto link = ReadLink(*file);
        if (!link)
        {
            return std::unexpected(link.error());
        }
        return OpenedChild{.Kind = *kind, .File = {}, .Link = *std::move(link)};
    }
    if (!readFile && *kind == EntryKind::kDirectory)
    {
        // 只对目录请求列表权限，并核对这次打开的句柄仍绑定同一个目录。
        auto directory = OpenNamed(parent, name, FILE_GENERIC_READ);
        if (!directory)
        {
            return std::unexpected(directory.error());
        }
        const auto identity = file->Identity();
        const auto reopened = directory->Identity();
        const auto reopenedKind = OpenedKind(*directory);
        if (!identity || !reopened || *identity != *reopened || reopenedKind != EntryKind::kDirectory)
        {
            return std::unexpected(std::make_error_code(std::errc::state_not_recoverable));
        }
        file = std::move(directory);
    }
    return OpenedChild{.Kind = *kind, .File = *std::move(file), .Link = {}};
}
#else
[[nodiscard]] EntryKind KindOf(mode_t mode)
{
    if (S_ISDIR(mode))
    {
        return EntryKind::kDirectory;
    }
    if (S_ISREG(mode))
    {
        return EntryKind::kFile;
    }
    return S_ISLNK(mode) ? EntryKind::kLink : EntryKind::kOther;
}

[[nodiscard]] std::expected<EntryKind, std::error_code> EntryType(const AssetFile& parent, const fs::path& name)
{
    struct stat info{};
    if (fstatat(parent.Native(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0)
    {
        return std::unexpected(LastNativeError());
    }
    return KindOf(info.st_mode);
}

[[nodiscard]] std::expected<fs::path, std::error_code> ReadLink(const AssetFile& parent, const fs::path& name)
{
    constexpr std::size_t kLinkSize = 4096;
    std::array<char, kLinkSize> target{};
    const auto count = readlinkat(parent.Native(), name.c_str(), target.data(), target.size());
    if (count < 0)
    {
        return std::unexpected(LastNativeError());
    }
    if (static_cast<std::size_t>(count) == target.size())
    {
        return std::unexpected(std::make_error_code(std::errc::filename_too_long));
    }
    return fs::path(std::string_view(target.data(), static_cast<std::size_t>(count)));
}

[[nodiscard]] std::expected<OpenedChild, std::error_code> OpenChild(const AssetFile& parent, const fs::path& name,
                                                                    bool readFile)
{
    const auto before = EntryType(parent, name);
    if (!before)
    {
        return std::unexpected(before.error());
    }
    if (*before == EntryKind::kLink)
    {
        auto link = ReadLink(parent, name);
        if (!link)
        {
            return std::unexpected(link.error());
        }
        return OpenedChild{.Kind = *before, .File = {}, .Link = *std::move(link)};
    }
    if (*before == EntryKind::kOther || (!readFile && *before == EntryKind::kFile))
    {
        return OpenedChild{.Kind = *before, .File = {}, .Link = {}};
    }
    constexpr int kFlags = O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC;
    const auto descriptor = openat(parent.Native(), name.c_str(), kFlags);
    if (descriptor < 0)
    {
        return std::unexpected(LastNativeError());
    }
    AssetFile file(descriptor);
    struct stat info{};
    if (fstat(file.Native(), &info) != 0)
    {
        return std::unexpected(LastNativeError());
    }
    return OpenedChild{.Kind = KindOf(info.st_mode), .File = std::move(file), .Link = {}};
}
#endif

[[nodiscard]] std::expected<Directory, std::error_code> MakeDirectory(Directory parent, AssetFile file,
                                                                      const fs::path& component = {})
{
    const auto identity = file.Identity();
    if (!identity)
    {
        return std::unexpected(identity.error());
    }
    return std::make_shared<AssetDirectory>(AssetDirectory{
        .Parent = std::move(parent),
        .File = std::move(file),
        .Identity = *identity,
        .Component = component,
    });
}

[[nodiscard]] fs::path ResolvedRelative(const AssetDirectory& directory, const fs::path& filename)
{
    std::vector<const fs::path*> components;
    for (const auto* current = &directory; current->Parent; current = current->Parent.get())
    {
        components.push_back(&current->Component);
    }
    fs::path relative;
    for (const auto* component : components | std::views::reverse)
    {
        relative /= *component;
    }
    return relative / filename;
}
} // namespace

AssetFile::AssetFile(NativeHandle handle)
    : Handle(handle)
{
}

AssetFile::AssetFile(AssetFile&& other) noexcept
    : Handle(std::exchange(other.Handle, kClosed))
{
}

AssetFile& AssetFile::operator=(AssetFile&& other) noexcept
{
    AssetFile replacement(std::move(other));
    std::swap(Handle, replacement.Handle);
    return *this;
}

AssetFile::~AssetFile()
{
    if (Handle != kClosed)
    {
#ifdef _WIN32
        CloseHandle(Handle);
#else
        close(Handle);
#endif
    }
}

std::expected<PhysicalIdentity, std::error_code> AssetFile::Identity() const
{
#ifdef _WIN32
    FILE_ID_INFO info{};
    if (GetFileInformationByHandleEx(Handle, FileIdInfo, &info, sizeof(info)) == 0)
    {
        return std::unexpected(LastNativeError());
    }
    const auto [first, second] = std::bit_cast<std::array<std::uint64_t, 2>>(info.FileId);
    return PhysicalIdentity{info.VolumeSerialNumber, first, second};
#else
    struct stat info{};
    if (fstat(Handle, &info) != 0)
    {
        return std::unexpected(LastNativeError());
    }
    return PhysicalIdentity{static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino), 0};
#endif
}

std::expected<std::size_t, std::error_code> AssetFile::Read(std::span<char> buffer) const
{
#ifdef _WIN32
    DWORD size = 0;
    if (ReadFile(Handle, buffer.data(), static_cast<DWORD>(buffer.size()), &size, nullptr) != 0)
    {
        return size;
    }
#else
    ssize_t size = 0;
    do
    {
        size = read(Handle, buffer.data(), buffer.size());
    } while (size < 0 && errno == EINTR);
    if (size >= 0)
    {
        return static_cast<std::size_t>(size);
    }
#endif
    return std::unexpected(LastNativeError());
}

std::expected<Directory, std::error_code> OpenRoot(const fs::path& canonical)
{
#ifdef _WIN32
    constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    constexpr DWORD kFlags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    auto* const handle = CreateFileW(canonical.c_str(), GENERIC_READ, kShare, nullptr, OPEN_EXISTING, kFlags, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return std::unexpected(LastNativeError());
    }
    AssetFile root(handle);
    const auto kind = OpenedKind(root);
    if (!kind || *kind != EntryKind::kDirectory)
    {
        return std::unexpected(kind ? std::make_error_code(std::errc::not_a_directory) : kind.error());
    }
    const auto needed = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED);
    if (needed == 0)
    {
        return std::unexpected(LastNativeError());
    }
    std::wstring actual(needed, L'\0');
    const auto length = GetFinalPathNameByHandleW(handle, actual.data(), needed, FILE_NAME_NORMALIZED);
    if (length == 0 || length >= needed)
    {
        return std::unexpected(length == 0 ? LastNativeError() : std::make_error_code(std::errc::io_error));
    }
    actual.resize(length);
    if (DosPath(actual) != canonical)
    {
        return std::unexpected(std::make_error_code(std::errc::permission_denied));
    }
    return MakeDirectory({}, std::move(root));
#else
    // 从宿主根逐层打开已经规范化的挂载根，拒绝中途出现的链接。
    constexpr int kFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    const auto descriptor = open(canonical.root_path().c_str(), kFlags);
    if (descriptor < 0)
    {
        return std::unexpected(LastNativeError());
    }
    AssetFile current(descriptor);
    for (const auto& component : canonical.relative_path())
    {
        const auto child = openat(current.Native(), component.c_str(), kFlags);
        if (child < 0)
        {
            return std::unexpected(LastNativeError());
        }
        current = AssetFile(child);
    }
    return MakeDirectory({}, std::move(current));
#endif
}

std::expected<AssetFile, std::error_code> OpenEditFile(const AssetDirectory& directory, const fs::path& name,
                                                       EditAccess access)
{
    if (name != name.filename() || !HasPortableAssetPath(name) || name == ".")
    {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
    const bool create = access == EditAccess::kCreate || access == EditAccess::kStage;
    const bool transfer = access == EditAccess::kTransfer || access == EditAccess::kStage;
#ifdef _WIN32
    const ULONG sharedRead = access == EditAccess::kRead ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE
                                                         : FILE_SHARE_READ | FILE_SHARE_DELETE;
    const ULONG share = transfer ? FILE_SHARE_READ : sharedRead;
    auto file = OpenNamed(directory.File, name,
                          create ? FILE_GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE
                                 : FILE_GENERIC_READ | (transfer ? DELETE : 0),
                          create ? FILE_CREATE : FILE_OPEN, share);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    // FILE_CREATE 独占创建普通文件，创建后立即将清理责任交给调用方。
    if (!create && OpenedKind(*file) != EntryKind::kFile)
    {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
    if (access == EditAccess::kTransfer)
    {
        FILE_STANDARD_INFO info{};
        if (GetFileInformationByHandleEx(file->Native(), FileStandardInfo, &info, sizeof(info)) == 0 ||
            info.NumberOfLinks != 1)
        {
            return std::unexpected(std::make_error_code(std::errc::invalid_argument));
        }
    }
    return file;
#else
    const auto descriptor =
        openat(directory.File.Native(), name.c_str(),
               O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (create ? O_WRONLY | O_CREAT | O_EXCL : O_RDONLY), 0666);
    if (descriptor < 0)
    {
        return std::unexpected(LastNativeError());
    }
    AssetFile file(descriptor);
    struct stat info{};
    if (fstat(descriptor, &info) != 0 || !S_ISREG(info.st_mode) ||
        (transfer && (info.st_nlink != 1 || flock(descriptor, LOCK_EX | LOCK_NB) != 0)))
    {
        return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
    return file;
#endif
}

bool WriteEditFile(const AssetFile& file, std::string_view bytes)
{
    while (!bytes.empty())
    {
#ifdef _WIN32
        DWORD count{};
        const auto amount = static_cast<DWORD>((std::min)(bytes.size(), static_cast<std::size_t>(MAXDWORD)));
        if (WriteFile(file.Native(), bytes.data(), amount, &count, nullptr) == 0 || count == 0)
#else
        const auto count = write(file.Native(), bytes.data(), bytes.size());
        if (count <= 0)
#endif
        {
            return false;
        }
        bytes.remove_prefix(static_cast<std::size_t>(count));
    }
#ifdef _WIN32
    return FlushFileBuffers(file.Native()) != 0;
#else
    return fsync(file.Native()) == 0;
#endif
}

namespace
{
[[nodiscard]] bool IsMember(const AssetDirectory& parent, const fs::path& name, const AssetFile& file)
{
    const auto member = OpenEditFile(parent, name, EditAccess::kRead);
    const auto id = file.Identity();
    return member && id && member->Identity() == *id;
}
} // namespace

bool TransferEditFile(const AssetDirectory& parent, const fs::path& name, const AssetFile& file,
                      const AssetDirectory& target, const fs::path& destination)
{
    if (destination != destination.filename() || destination == "." || !HasPortableAssetPath(destination) ||
        !IsMember(parent, name, file))
    {
        return false;
    }
#ifdef _WIN32
    // Windows 以已有文件句柄和目标目录句柄定位。ReplaceIfExists 保持为零。
    constexpr auto kOffset = offsetof(FILE_RENAME_INFO, FileName);
    const auto& spelling = destination.native();
    if (spelling.size() > USHRT_MAX / sizeof(wchar_t))
    {
        return false;
    }
    FILE_RENAME_INFO info{};
    info.RootDirectory = target.File.Native();
    info.FileNameLength = static_cast<DWORD>(spelling.size() * sizeof(wchar_t));
    std::vector<std::byte> buffer(kOffset + info.FileNameLength + sizeof(wchar_t));
    std::memcpy(buffer.data(), &info, kOffset);
    std::memcpy(std::span(buffer).subspan(kOffset).data(), spelling.data(), info.FileNameLength);
    IO_STATUS_BLOCK status{};
    constexpr ULONG kFileRenameInformation = 10;
    return NtSetInformationFile(file.Native(), &status, buffer.data(), static_cast<ULONG>(buffer.size()),
                                kFileRenameInformation) >= 0;
#elifdef __APPLE__
    return renameatx_np(parent.File.Native(), name.c_str(), target.File.Native(), destination.c_str(), RENAME_EXCL) ==
           0;
#else
    return renameat2(parent.File.Native(), name.c_str(), target.File.Native(), destination.c_str(), RENAME_NOREPLACE) ==
           0;
#endif
}

bool RemoveEditFile(const AssetDirectory& parent, const fs::path& name, const AssetFile& file)
{
    if (!IsMember(parent, name, file))
    {
        return false;
    }
#ifdef _WIN32
    FILE_DISPOSITION_INFO disposition{.DeleteFile = TRUE};
    return SetFileInformationByHandle(file.Native(), FileDispositionInfo, &disposition, sizeof(disposition)) != 0;
#else
    return unlinkat(parent.File.Native(), name.c_str(), 0) == 0;
#endif
}

DirectoryEntries ListDirectory(const AssetDirectory& directory)
{
    DirectoryEntries result;
#ifdef _WIN32
    constexpr std::size_t kBufferSize = 64UZ * 1024UZ;
    std::array<std::byte, kBufferSize> buffer{};
    auto infoClass = FileFullDirectoryRestartInfo;
    while (GetFileInformationByHandleEx(directory.File.Native(), infoClass, buffer.data(),
                                        static_cast<DWORD>(buffer.size())) != 0)
    {
        auto entry = std::span<const std::byte>(buffer);
        while (!entry.empty())
        {
            FILE_FULL_DIR_INFO info{};
            constexpr std::size_t kNameOffset = offsetof(FILE_FULL_DIR_INFO, FileName);
            if (entry.size() < kNameOffset)
            {
                result.Error = std::make_error_code(std::errc::io_error);
                return result;
            }
            std::memcpy(&info, entry.data(), kNameOffset);
            if (info.FileNameLength % sizeof(wchar_t) != 0 || info.FileNameLength > entry.size() - kNameOffset ||
                info.NextEntryOffset > entry.size())
            {
                result.Error = std::make_error_code(std::errc::io_error);
                return result;
            }
            std::wstring name(info.FileNameLength / sizeof(wchar_t), L'\0');
            std::memcpy(name.data(), entry.subspan(kNameOffset).data(), info.FileNameLength);
            if (name != L"." && name != L"..")
            {
                result.Entries.push_back({.Name = fs::path(std::move(name)), .Kind = KindOf(info.FileAttributes)});
            }
            entry = info.NextEntryOffset == 0 ? std::span<const std::byte>{} : entry.subspan(info.NextEntryOffset);
        }
        infoClass = FileFullDirectoryInfo;
    }
    if (GetLastError() != ERROR_NO_MORE_FILES)
    {
        result.Error = LastNativeError();
    }
#else
    constexpr int kFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    const auto descriptor = openat(directory.File.Native(), ".", kFlags);
    if (descriptor < 0)
    {
        result.Error = LastNativeError();
        return result;
    }
    auto* const handle = fdopendir(descriptor);
    if (handle == nullptr)
    {
        result.Error = LastNativeError();
        close(descriptor);
        return result;
    }
    const std::unique_ptr<DIR, decltype(&closedir)> listing(handle, closedir);
    while (true)
    {
        errno = 0;
        const auto* const entry = readdir(listing.get());
        if (entry == nullptr)
        {
            result.Error = LastNativeError();
            break;
        }
        const std::string_view name(entry->d_name);
        if (name == "." || name == "..")
        {
            continue;
        }
        fs::path path(name);
        auto kind = EntryKind::kOther;
        switch (entry->d_type)
        {
        case DT_UNKNOWN:
            kind = EntryType(directory.File, path).value_or(EntryKind::kUnknown);
            break;
        case DT_DIR:
            kind = EntryKind::kDirectory;
            break;
        case DT_LNK:
            kind = EntryKind::kLink;
            break;
        case DT_REG:
            kind = EntryKind::kFile;
            break;
        default:
            break;
        }
        result.Entries.push_back({.Name = std::move(path), .Kind = kind});
    }
#endif
    return result;
}

std::expected<ResolvedEntry, AssetIssue> ResolveEntry(const Directory& root, Directory parent,
                                                      const fs::path& canonicalRoot, const fs::path& relative,
                                                      std::string_view key, std::string_view location, bool readFile,
                                                      ParentTraversal traversal)
{
    const auto failure = [&](AssetIssueCategory category, std::string_view reason)
    {
        return std::unexpected(AssetIssue{
            .Category = category,
            .Key = std::string(key),
            .Location = std::string(location),
            .RelatedIdentity = {},
            .Reason = std::string(reason),
        });
    };
    const auto outside = [&] { return failure(AssetIssueCategory::kOutsideRoot, "路径越过挂载根"); };
    const auto boundary = traversal == ParentTraversal::kWithinMount ? relative.lexically_normal() : relative;
    if (boundary.has_root_path() || std::ranges::any_of(boundary, [](const auto& part) { return part == ".."; }))
    {
        return outside();
    }
    if (!HasPortableAssetPath(boundary))
    {
        return failure(AssetIssueCategory::kInvalidPath, "不是可移植的挂载相对路径");
    }

    constexpr unsigned kLinkLimit = 40;
    unsigned links = 0;
    std::deque<fs::path> pending(relative.begin(), relative.end());
    while (!pending.empty())
    {
        const auto component = std::move(pending.front());
        pending.pop_front();
        if (component.empty() || component == ".")
        {
            continue;
        }
        if (component == "..")
        {
            if (!parent->Parent)
            {
                return outside();
            }
            parent = parent->Parent;
            continue;
        }
        if (!HasPortableAssetPath(component))
        {
            return failure(AssetIssueCategory::kInvalidPath, "链接目标包含不可移植的路径分量");
        }
        auto child = OpenChild(parent->File, component, readFile);
        if (!child)
        {
            return failure(AssetIssueCategory::kUnreadable, child.error().message());
        }
        if (child->Kind == EntryKind::kLink)
        {
            if (++links > kLinkLimit)
            {
                return failure(AssetIssueCategory::kDirectoryCycle, "链接链存在环或超过解析深度");
            }
            auto& target = child->Link;
            if (target.has_root_path())
            {
                if (!target.is_absolute())
                {
                    return outside();
                }
                target = target.lexically_relative(canonicalRoot);
                if (target.empty() || *target.begin() == "..")
                {
                    return outside();
                }
                parent = root;
            }
            pending.insert(pending.begin(), target.begin(), target.end());
            continue;
        }
        if (child->Kind == EntryKind::kDirectory)
        {
            auto directory = MakeDirectory(std::move(parent), std::move(child->File), component);
            if (!directory)
            {
                return failure(AssetIssueCategory::kUnreadable, directory.error().message());
            }
            parent = *std::move(directory);
            continue;
        }
        // 即使下一段是 .、.. 或结尾的分隔符，普通文件也不能继续遍历。
        if (!pending.empty())
        {
            return failure(AssetIssueCategory::kUnreadable, "链接目标的中间路径不是目录");
        }
        return ResolvedEntry{
            .Kind = child->Kind,
            .Folder = {},
            .File = std::move(child->File),
            .Relative = ResolvedRelative(*parent, component),
        };
    }
    return ResolvedEntry{.Kind = EntryKind::kDirectory, .Folder = std::move(parent), .File = {}};
}
} // namespace pg::asset_tools::detail
