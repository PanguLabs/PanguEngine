#include "FileSource.h"
#include "Catalog.h"

#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <bit>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <fileapi.h>
#include <handleapi.h>
#include <libloaderapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <processthreadsapi.h>
#include <winbase.h>
#include <winnt.h>
#include <winternl.h>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__) && !defined(__ANDROID__)
#include <linux/openat2.h>
#include <sys/syscall.h>
#endif
#endif

namespace pg::deployment
{
namespace
{
namespace fs = std::filesystem;

[[nodiscard]] std::unexpected<DeploymentError> Fail(DeploymentErrorCode code, std::string_view name)
{
    return std::unexpected(DeploymentError{.Code = code, .Field = "source", .Member = std::string{name}});
}

[[nodiscard]] bool IsRelative(std::string_view name)
{
    if (name.empty() || name.starts_with('/') || name.ends_with('/') || name.contains("//") || name.contains('\\') ||
        !asset::detail::IsValidUtf8(name) || name.size() > kMaxDeploymentStringBytes * 2)
    {
        return false;
    }
    const fs::path path{std::u8string{name.begin(), name.end()}};
    return !path.has_root_path() && std::ranges::all_of(path, asset::detail::IsPortableAssetComponent);
}

enum class FileType : std::uint8_t
{
    kDirectory,
    kFile,
};

#ifdef _WIN32
using Native = HANDLE;
[[nodiscard]] Native Invalid() { return INVALID_HANDLE_VALUE; }
void Close(Native handle) { CloseHandle(handle); }
#else
using Native = int;
[[nodiscard]] Native Invalid() { return -1; }
void Close(Native handle) { close(handle); }
#endif

class Handle
{
public:
    explicit Handle(Native value)
        : Value(value)
    {
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept
        : Value(std::exchange(other.Value, Invalid()))
    {
    }
    Handle& operator=(Handle&& other) noexcept
    {
        std::swap(Value, other.Value);
        return *this;
    }
    ~Handle()
    {
        if (Value != Invalid())
        {
            Close(Value);
        }
    }

    [[nodiscard]] Native Get() const { return Value; }
    [[nodiscard]] bool Valid() const { return Value != Invalid(); }

private:
    Native Value;
};

#ifdef _WIN32
using FileInfo = BY_HANDLE_FILE_INFORMATION;
constexpr DWORD kDirectoryAccess = FILE_TRAVERSE | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
// 目录在视图释放前不能被重命名或删除。入口文件只在一次读取期间持有。
constexpr DWORD kDirectoryShare = FILE_SHARE_READ | FILE_SHARE_WRITE;
constexpr DWORD kFileShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

[[nodiscard]] bool Inspect(Native handle, FileType type, FileInfo& info)
{
    if (GetFileType(handle) != FILE_TYPE_DISK || GetFileInformationByHandle(handle, &info) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        return false;
    }
    const bool directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return type == FileType::kDirectory ? directory : !directory && info.nNumberOfLinks == 1;
}

[[nodiscard]] Handle OpenRoot(const fs::path& path)
{
    return Handle{CreateFileW(path.c_str(), kDirectoryAccess, kDirectoryShare, nullptr, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
}

[[nodiscard]] bool HasSpelling(Native handle, std::wstring_view name)
{
    constexpr DWORD kFlags = FILE_NAME_NORMALIZED | VOLUME_NAME_NT;
    const auto capacity = GetFinalPathNameByHandleW(handle, nullptr, 0, kFlags);
    std::wstring path(capacity, L'\0');
    const auto written = GetFinalPathNameByHandleW(handle, path.data(), capacity, kFlags);
    if (written == 0 || written >= capacity)
    {
        return false;
    }
    path.resize(written);
    return std::wstring_view{path}.substr(path.find_last_of(L'\\') + 1) == name;
}

[[nodiscard]] Handle OpenChild(Native parent, std::string_view component, FileType type, FileInfo& info,
                               bool listDirectories)
{
    auto* const library = GetModuleHandleW(L"ntdll.dll");
    // NtOpenFile 通过系统 DLL 导出，使用 SDK 定义的函数签名。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    static const auto kOpen = reinterpret_cast<decltype(&NtOpenFile)>(GetProcAddress(library, "NtOpenFile"));
    if (kOpen == nullptr)
    {
        return Handle{Invalid()};
    }
    auto wide = fs::path{std::u8string{component.begin(), component.end()}}.wstring();
    const auto length = static_cast<USHORT>(wide.size() * sizeof(wchar_t));
    UNICODE_STRING name{.Length = length, .MaximumLength = length, .Buffer = wide.data()};
    OBJECT_ATTRIBUTES attributes{.Length = sizeof(OBJECT_ATTRIBUTES), .RootDirectory = parent, .ObjectName = &name};
    IO_STATUS_BLOCK status{};
    HANDLE result = Invalid();
    const bool directory = type == FileType::kDirectory;
    const auto directoryAccess = listDirectories ? kDirectoryAccess | FILE_LIST_DIRECTORY : kDirectoryAccess;
    const auto access = directory ? directoryAccess : FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
    if (kOpen(&result, access, &attributes, &status, directory ? kDirectoryShare : kFileShare,
              FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT) < 0)
    {
        return Handle{Invalid()};
    }
    Handle handle{result};
    return Inspect(handle.Get(), type, info) && HasSpelling(handle.Get(), wide) ? std::move(handle) : Handle{Invalid()};
}

[[nodiscard]] auto Volume(const FileInfo& info) { return info.dwVolumeSerialNumber; }
[[nodiscard]] std::uint64_t Size(const FileInfo& info)
{
    return (std::uint64_t{info.nFileSizeHigh} << 32U) | info.nFileSizeLow;
}

[[nodiscard]] std::optional<std::size_t> ReadSome(Native handle, std::span<std::byte> data)
{
    DWORD count{};
    if (ReadFile(handle, data.data(), static_cast<DWORD>(data.size()), &count, nullptr) == 0)
    {
        return {};
    }
    return count;
}
#else
using FileInfo = struct stat;

[[nodiscard]] bool Inspect(Native handle, FileType type, FileInfo& info)
{
    if (fstat(handle, &info) != 0)
    {
        return false;
    }
    return type == FileType::kDirectory ? S_ISDIR(info.st_mode)
                                        : S_ISREG(info.st_mode) && info.st_nlink == 1 && info.st_size >= 0;
}

[[nodiscard]] Handle OpenRoot(const fs::path& path)
{
    return Handle{open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_DIRECTORY)};
}

[[nodiscard]] bool HasSpelling(Native parent, std::string_view name, const FileInfo& info)
{
    // 用相对句柄打开独立的目录迭代游标，保持并发读取互不影响。
    const auto scan = openat(parent, ".", O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    std::unique_ptr<DIR, decltype(&closedir)> stream{scan < 0 ? nullptr : fdopendir(scan), closedir};
    if (!stream)
    {
        if (scan >= 0)
        {
            close(scan);
        }
        return false;
    }
    while (const auto* entry = readdir(stream.get()))
    {
        // POSIX 目录记录以 NUL 结尾。比较目录项的原始拼写和 inode。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-array-to-pointer-decay)
        if (name == entry->d_name && info.st_ino == entry->d_ino)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] Native OpenAt(Native parent, const std::string& name, int flags)
{
#if defined(__linux__) && !defined(__ANDROID__)
    // 同卷 bind mount 不会改变 st_dev，Linux 同时限制挂载边界。
    const open_how how{.flags = static_cast<std::uint64_t>(flags),
                       .resolve = RESOLVE_NO_XDEV | RESOLVE_NO_SYMLINKS | RESOLVE_BENEATH};
    return static_cast<Native>(syscall(SYS_openat2, parent, name.c_str(), &how, sizeof(how)));
#else
    return openat(parent, name.c_str(), flags);
#endif
}

[[nodiscard]] Handle OpenChild(Native parent, std::string_view component, FileType type, FileInfo& info,
                               bool /*listDirectories*/)
{
    const auto flags =
        O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (type == FileType::kDirectory ? O_DIRECTORY : 0);
    Handle handle{OpenAt(parent, std::string{component}, flags)};
    return handle.Valid() && Inspect(handle.Get(), type, info) && HasSpelling(parent, component, info)
               ? std::move(handle)
               : Handle{Invalid()};
}

[[nodiscard]] auto Volume(const FileInfo& info) { return info.st_dev; }
[[nodiscard]] std::uint64_t Size(const FileInfo& info) { return static_cast<std::uint64_t>(info.st_size); }

[[nodiscard]] std::optional<std::size_t> ReadSome(Native handle, std::span<std::byte> data)
{
    ssize_t count{};
    do
    {
        count = read(handle, data.data(), data.size());
    } while (count < 0 && errno == EINTR);
    return count < 0 ? std::nullopt : std::optional{static_cast<std::size_t>(count)};
}
#endif

struct Opened
{
    Handle File;
    FileInfo Info;
};

[[nodiscard]] std::optional<PhysicalFileIdentity> IdentityOf(const Opened& opened)
{
    // 保持与 AssetTools 使用的文件身份表示一致。
#ifdef _WIN32
    FILE_ID_INFO info{};
    if (GetFileInformationByHandleEx(opened.File.Get(), FileIdInfo, &info, sizeof(info)) == 0)
    {
        return std::nullopt;
    }
    const auto [first, second] = std::bit_cast<std::array<std::uint64_t, 2>>(info.FileId);
    return PhysicalFileIdentity{info.VolumeSerialNumber, first, second};
#else
    return PhysicalFileIdentity{static_cast<std::uint64_t>(opened.Info.st_dev),
                                static_cast<std::uint64_t>(opened.Info.st_ino), 0};
#endif
}

[[nodiscard]] std::optional<PhysicalFileStamp> StampOf(const Opened& opened)
{
    const auto identity = IdentityOf(opened);
    FileInfo info{};
    if (!identity || !Inspect(opened.File.Get(), FileType::kFile, info))
    {
        return {};
    }
#ifdef _WIN32
    FILE_BASIC_INFO basic{};
    if (GetFileInformationByHandleEx(opened.File.Get(), FileBasicInfo, &basic, sizeof(basic)) == 0)
    {
        return {};
    }
    return PhysicalFileStamp{
        .Identity = *identity,
        .Length = Size(info),
        .Modified = {basic.LastWriteTime.QuadPart, 0},
        .Changed = {basic.ChangeTime.QuadPart, 0},
    };
#else
#ifdef __APPLE__
    const auto& modified = info.st_mtimespec;
    const auto& changed = info.st_ctimespec;
#else
    const auto& modified = info.st_mtim;
    const auto& changed = info.st_ctim;
#endif
    return PhysicalFileStamp{
        .Identity = *identity,
        .Length = Size(info),
        .Modified = {modified.tv_sec, modified.tv_nsec},
        .Changed = {changed.tv_sec, changed.tv_nsec},
    };
#endif
}

[[nodiscard]] Checked<Opened> Walk(Native root, const FileInfo& rootInfo, std::string_view name, FileType lastType,
                                   bool listDirectories)
{
    Handle parent{Invalid()};
    auto remaining = name;
    while (!remaining.empty())
    {
        const auto slash = remaining.find('/');
        const auto type = slash == std::string_view::npos ? lastType : FileType::kDirectory;
        FileInfo info{};
        const bool list = listDirectories && slash == std::string_view::npos;
        auto child = OpenChild(parent.Valid() ? parent.Get() : root, remaining.substr(0, slash), type, info, list);
        if (!child.Valid() || Volume(info) != Volume(rootInfo))
        {
            return Fail(DeploymentErrorCode::kPath, name);
        }
        if (slash == std::string_view::npos)
        {
            return Opened{.File = std::move(child), .Info = info};
        }
        parent = std::move(child);
        remaining.remove_prefix(slash + 1);
    }
    return Fail(DeploymentErrorCode::kPath, name);
}

[[nodiscard]] Checked<Bytes> ReadWhole(const Opened& opened, std::string_view name, std::uint64_t limit)
{
    const auto size = Size(opened.Info);
    Bytes bytes;
    if (size > limit || std::cmp_greater(size, bytes.max_size()))
    {
        return Fail(DeploymentErrorCode::kLimit, name);
    }
    bytes.resize(static_cast<std::size_t>(size));
    auto remaining = std::span{bytes};
    constexpr std::size_t kReadChunk = std::size_t{1024} * 1024U;
    while (!remaining.empty())
    {
        const auto read = ReadSome(opened.File.Get(), remaining.first(std::min(remaining.size(), kReadChunk)));
        if (!read || *read == 0)
        {
            return Fail(DeploymentErrorCode::kField, name);
        }
        remaining = remaining.subspan(*read);
    }
    std::array<std::byte, 1> tail{};
    if (ReadSome(opened.File.Get(), tail) != 0)
    {
        return Fail(DeploymentErrorCode::kField, name);
    }
    return bytes;
}
} // namespace

struct Source::FileDirectory
{
    Opened Root;
    bool ListDirectories{};
};

struct Source::Package
{
    std::mutex Mutex;
    std::shared_ptr<const Reader> Callback;
};

Source::Source(Reader reader)
    : Pack(std::make_shared<Package>())
{
    if (reader)
    {
        Pack->Callback = std::make_shared<const Reader>(std::move(reader));
    }
}

void Source::RetirePackage() const
{
    // 在锁外析构最后一个回调，允许提供方归还 JNI 引用。
    std::shared_ptr<const Reader> retired;
    if (Pack)
    {
        const std::scoped_lock lock(Pack->Mutex);
        retired = std::move(Pack->Callback);
    }
}

bool Source::HasReader() const
{
    if (!Pack)
    {
        return Directory != nullptr;
    }
    const std::scoped_lock lock(Pack->Mutex);
    return Pack->Callback != nullptr;
}

Source::Source(std::shared_ptr<const FileDirectory> directory)
    : Directory(std::move(directory))
{
}

Checked<Bytes> Source::Read(std::string_view name, std::uint64_t limit) const
{
    if (!IsRelative(name))
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    if (Directory)
    {
        const auto file = Walk(Directory->Root.File.Get(), Directory->Root.Info, name, FileType::kFile, false);
        if (!file)
        {
            return std::unexpected(file.error());
        }
        return ReadWhole(*file, name, limit);
    }
    std::shared_ptr<const Reader> reader;
    if (Pack)
    {
        const std::scoped_lock lock(Pack->Mutex);
        reader = Pack->Callback;
    }
    if (!reader)
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    auto bytes = (*reader)(Prefix + std::string{name}, limit);
    if (bytes && bytes->size() > limit)
    {
        return Fail(DeploymentErrorCode::kLimit, name);
    }
    return bytes;
}

Checked<IdentifiedFile> Source::ReadIdentifiedFile(std::string_view name, std::uint64_t limit) const
{
    if (!IsRelative(name) || !Directory)
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    const auto file = Walk(Directory->Root.File.Get(), Directory->Root.Info, name, FileType::kFile, false);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    const auto identity = IdentityOf(*file);
    if (!identity)
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    auto bytes = ReadWhole(*file, name, limit);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    return IdentifiedFile{.Content = std::move(*bytes), .Identity = *identity};
}

Checked<StampedFile> Source::ReadStampedFile(std::string_view name, std::uint64_t limit) const
{
    if (!IsRelative(name) || !Directory)
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    const auto file = Walk(Directory->Root.File.Get(), Directory->Root.Info, name, FileType::kFile, false);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    const auto before = StampOf(*file);
    if (!before || before->Length != Size(file->Info))
    {
        return Fail(DeploymentErrorCode::kConflict, name);
    }
    auto bytes = ReadWhole(*file, name, limit);
    if (!bytes)
    {
        return std::unexpected(std::move(bytes.error()));
    }
    if (StampOf(*file) != before)
    {
        return Fail(DeploymentErrorCode::kConflict, name);
    }
    return StampedFile{.Content = std::move(*bytes), .Stamp = *before};
}

Checked<PhysicalFileStamp> Source::ReadFileStamp(std::string_view name) const
{
    if (!IsRelative(name) || !Directory)
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    const auto file = Walk(Directory->Root.File.Get(), Directory->Root.Info, name, FileType::kFile, false);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    const auto stamp = StampOf(*file);
    if (!stamp)
    {
        return Fail(DeploymentErrorCode::kPath, name);
    }
    return *stamp;
}

Checked<Source> Source::Bind(std::string_view directory) &&
{
    if (!IsRelative(directory))
    {
        return Fail(DeploymentErrorCode::kPath, directory);
    }
    if (Directory)
    {
        auto root = Walk(Directory->Root.File.Get(), Directory->Root.Info, directory, FileType::kDirectory,
                         Directory->ListDirectories);
        if (!root)
        {
            return std::unexpected(root.error());
        }
        return Source{std::make_shared<FileDirectory>(
            FileDirectory{.Root = std::move(*root), .ListDirectories = Directory->ListDirectories})};
    }
    Prefix.append(directory).push_back('/');
    return std::move(*this);
}

Checked<Source> OpenFiles(const fs::path& root)
{
    // 去掉末尾分隔符，避免目录链接被当成中间段。
    auto directory = root;
    while (directory.has_relative_path() && !directory.has_filename())
    {
        directory = directory.parent_path();
    }
    auto handle = OpenRoot(directory);
    FileInfo info{};
    if (!handle.Valid() || !Inspect(handle.Get(), FileType::kDirectory, info))
    {
        const auto text = root.generic_u8string();
        return Fail(DeploymentErrorCode::kPath, std::string{text.begin(), text.end()});
    }
    return Source{std::make_shared<Source::FileDirectory>(
        Source::FileDirectory{.Root = {.File = std::move(handle), .Info = info}})};
}

Checked<Source> OpenFilesFromHandle(NativeDirectoryHandle directory)
{
#ifdef _WIN32
    Native copy = Invalid();
    if (DuplicateHandle(GetCurrentProcess(), directory, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS) ==
        0)
    {
        return Fail(DeploymentErrorCode::kPath, {});
    }
    Handle handle{copy};
#else
    Handle handle{fcntl(directory, F_DUPFD_CLOEXEC, 0)};
#endif
    FileInfo info{};
    if (!handle.Valid() || !Inspect(handle.Get(), FileType::kDirectory, info))
    {
        return Fail(DeploymentErrorCode::kPath, {});
    }
    return Source{std::make_shared<Source::FileDirectory>(Source::FileDirectory{
        .Root = {.File = std::move(handle), .Info = info},
        .ListDirectories = true,
    })};
}

std::optional<NativeDirectoryHandle> BorrowFileDirectory(const Source& source)
{
    return source.Directory ? std::optional{source.Directory->Root.File.Get()} : std::nullopt;
}
} // namespace pg::deployment
