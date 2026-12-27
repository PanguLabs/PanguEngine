#include "RecordStore.h"

#include "CacheLocks.h"
#include "CacheObserver.h"

#include "DerivedDataCache.h"
#include "DerivedDataKey.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <ratio>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pg::ddc::detail
{
namespace
{
namespace fs = std::filesystem;

constexpr auto kRecords = "Records";
constexpr auto kContent = "Content";
constexpr auto kTemporary = "Temporary";
constexpr auto kQuarantine = "Quarantine";
constexpr auto kLocks = "Locks";
constexpr auto kAreaNames = std::to_array({kRecords, kContent, kTemporary, kQuarantine, kLocks});
constexpr std::string_view kHexDigits = "0123456789abcdef";
constexpr std::uint32_t kRecordVersion = 1;
constexpr std::size_t kMaxRecordBytes = std::size_t{16} * 1024 * 1024;
constexpr std::size_t kIoChunkBytes = std::size_t{1024} * 1024;
constexpr std::size_t kMaxValues = 4096;
constexpr std::size_t kMaxTextBytes = 4096;

struct ConflictRegistry
{
    std::mutex Mutex;
    std::unordered_set<fs::path> Paths;
};

ConflictRegistry& ProcessConflicts()
{
    static ConflictRegistry registry;
    return registry;
}

#ifdef _WIN32
using NativeHandle = HANDLE;
const NativeHandle kInvalidHandle = INVALID_HANDLE_VALUE;

std::wstring NativePath(fs::path path)
{
    path.make_preferred();
    const auto& text = path.native();
    return text.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + text.substr(2) : L"\\\\?\\" + text;
}
#else
using NativeHandle = int;
constexpr NativeHandle kInvalidHandle = -1;
#endif

fs::path FileSystemPath(const fs::path& path)
{
#ifdef _WIN32
    // 标准库的逐文件查询也需要 Windows 扩展长度路径。
    return fs::path{NativePath(path)};
#else
    return path;
#endif
}

class Handle
{
public:
    explicit Handle(const NativeHandle value)
        : Native{value}
    {
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept
        : Native{std::exchange(other.Native, kInvalidHandle)}
    {
    }
    Handle& operator=(Handle&& other) noexcept
    {
        if (this != &other)
        {
            Close();
            Native = std::exchange(other.Native, kInvalidHandle);
        }
        return *this;
    }
    ~Handle() { Close(); }

    [[nodiscard]] NativeHandle Release() { return std::exchange(Native, kInvalidHandle); }

    [[nodiscard]] NativeHandle Get() const { return Native; }
    [[nodiscard]] bool Valid() const { return Native != kInvalidHandle; }

    bool Close()
    {
        if (!Valid())
        {
            return true;
        }
        const auto value = std::exchange(Native, kInvalidHandle);
#ifdef _WIN32
        return CloseHandle(value) != 0;
#else
        return close(value) == 0;
#endif
    }

private:
    NativeHandle Native;
};

std::error_code LastError()
{
#ifdef _WIN32
    return {static_cast<int>(GetLastError()), std::system_category()};
#else
    return {errno, std::generic_category()};
#endif
}

Error FileError(const ErrorStage stage, const fs::path& path, const std::error_code error)
{
    const auto code = error == std::errc::no_such_file_or_directory ? ErrorCode::kNotFound : ErrorCode::kIo;
    return {.Stage = stage, .Path = path, .Key = {}, .Reason = error.message(), .Code = code};
}

Error InvalidRecord(const fs::path& path, const std::string& key, std::string reason)
{
    return {.Stage = ErrorStage::kReadRecord,
            .Path = path,
            .Key = key,
            .Reason = std::move(reason),
            .Code = ErrorCode::kCorrupt};
}

Error ReadBudgetExceeded(const fs::path& path, const std::string& key)
{
    return {
        .Stage = ErrorStage::kReadRecord,
        .Path = path,
        .Key = key,
        .Reason = "cache result exceeds the configured read budget",
        .Code = ErrorCode::kBudgetExceeded,
    };
}

// Windows 子路径操作期间固定每级目录，POSIX 子路径操作从目录描述符开始。
struct Directory
{
    fs::path Path;
    std::vector<Handle> Handles;

    [[nodiscard]] NativeHandle Current() const { return Handles.back().Get(); }
};

Result<Handle> OpenDirectoryComponent(const Directory& parent, const fs::path& name, const bool create,
                                      const ErrorStage stage)
{
    const auto path = parent.Path / name;
#ifdef _WIN32
    const auto open = [&]
    {
        return Handle{CreateFileW(NativePath(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    };
#else
    const auto open = [&]
    {
        const int base = parent.Handles.empty() ? AT_FDCWD : parent.Current();
        return Handle{openat(base, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    };
#endif
    auto entry = open();
    if (!entry.Valid())
    {
        const auto error = LastError();
        if (!create || error != std::errc::no_such_file_or_directory)
        {
            return std::unexpected(FileError(stage, path, error));
        }
#ifdef _WIN32
        if (CreateDirectoryW(NativePath(path).c_str(), nullptr) == 0 && GetLastError() != ERROR_ALREADY_EXISTS)
#else
        if (mkdirat(parent.Current(), name.c_str(), 0777) != 0 && errno != EEXIST)
#endif
        {
            return std::unexpected(FileError(stage, path, LastError()));
        }
        entry = open();
        if (!entry.Valid())
        {
            return std::unexpected(FileError(stage, path, LastError()));
        }
    }
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(entry.Get(), &info) == 0)
    {
        return std::unexpected(FileError(stage, path, LastError()));
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
    {
        return std::unexpected(Error{
            .Stage = stage, .Path = path, .Key = {}, .Reason = "expected a local directory", .Code = ErrorCode::kIo});
    }
#endif
    return entry;
}

Result<Directory> OpenDirectory(const fs::path& path, const ErrorStage stage, const bool create = false)
{
    Directory directory;
    auto root = OpenDirectoryComponent(directory, path.root_path(), false, stage);
    if (!root)
    {
        return std::unexpected(std::move(root.error()));
    }
    directory.Path = path.root_path();
    directory.Handles.push_back(std::move(*root));
    for (const auto& component : path.relative_path())
    {
        auto next = OpenDirectoryComponent(directory, component, create, stage);
        if (!next)
        {
            return std::unexpected(std::move(next.error()));
        }
        directory.Path /= component;
        directory.Handles.push_back(std::move(*next));
    }
    return directory;
}

Result<void> Before(const StoreAdapter& adapter, const StoreOperation operation, const fs::path& path)
{
    return adapter.BeforeOperation ? adapter.BeforeOperation(operation, path) : Result<void>{};
}

Result<std::uint64_t> AllocatedBytes(const Directory& directory, const fs::path& name)
{
    constexpr auto kStage = ErrorStage::kReadRecord;
    const auto path = directory.Path / name;
#ifdef _WIN32
    const Handle file{CreateFileW(NativePath(path).c_str(), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file.Valid() || GetFileInformationByHandle(file.Get(), &info) == 0)
    {
        return std::unexpected(FileError(kStage, path, LastError()));
    }
    constexpr auto kUnsupported = DWORD{FILE_ATTRIBUTE_REPARSE_POINT} | DWORD{FILE_ATTRIBUTE_DIRECTORY};
    if ((info.dwFileAttributes & kUnsupported) != 0)
    {
        return std::uint64_t{0};
    }
    constexpr auto kSparseOrCompressed = DWORD{FILE_ATTRIBUTE_SPARSE_FILE} | DWORD{FILE_ATTRIBUTE_COMPRESSED};
    if ((info.dwFileAttributes & kSparseOrCompressed) != 0)
    {
        FILE_COMPRESSION_INFO compression{};
        if (GetFileInformationByHandleEx(file.Get(), FileCompressionInfo, &compression, sizeof(compression)) == 0)
        {
            return std::unexpected(FileError(kStage, path, LastError()));
        }
        return static_cast<std::uint64_t>(compression.CompressedFileSize.QuadPart);
    }
    FILE_STANDARD_INFO standard{};
    if (GetFileInformationByHandleEx(file.Get(), FileStandardInfo, &standard, sizeof(standard)) == 0)
    {
        return std::unexpected(FileError(kStage, path, LastError()));
    }
    return static_cast<std::uint64_t>(standard.AllocationSize.QuadPart);
#else
    struct stat info{};
    if (fstatat(directory.Current(), name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0)
    {
        return std::unexpected(FileError(kStage, path, LastError()));
    }
    constexpr std::uint64_t kStatBlockBytes = 512;
    return S_ISREG(info.st_mode) ? static_cast<std::uint64_t>(info.st_blocks) * kStatBlockBytes : 0;
#endif
}

void TouchRecord(const Directory& directory, const fs::path& name, const std::chrono::system_clock::time_point now)
{
#ifdef _WIN32
    using FileTicks = std::chrono::duration<std::int64_t, std::ratio<1, 10'000'000>>;
    constexpr auto kEpochDifference = std::chrono::seconds{11'644'473'600};
    const auto ticks = static_cast<std::uint64_t>(
        std::chrono::duration_cast<FileTicks>(now.time_since_epoch() + kEpochDifference).count());
    const FILETIME time{.dwLowDateTime = static_cast<DWORD>(ticks), .dwHighDateTime = static_cast<DWORD>(ticks >> 32U)};
    const Handle file{CreateFileW(NativePath(directory.Path / name).c_str(), FILE_WRITE_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    constexpr auto kUnsupported = DWORD{FILE_ATTRIBUTE_DIRECTORY} | DWORD{FILE_ATTRIBUTE_REPARSE_POINT};
    if (file.Valid() && GetFileInformationByHandle(file.Get(), &info) != 0 &&
        (info.dwFileAttributes & kUnsupported) == 0 && info.nNumberOfLinks == 1)
    {
        static_cast<void>(SetFileTime(file.Get(), nullptr, nullptr, &time));
    }
#else
    const auto seconds = std::chrono::floor<std::chrono::seconds>(now.time_since_epoch());
    const auto fraction = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch() - seconds);
    const std::array times{
        timespec{.tv_sec = 0, .tv_nsec = UTIME_OMIT},
        timespec{.tv_sec = static_cast<time_t>(seconds.count()), .tv_nsec = static_cast<long>(fraction.count())},
    };
    const Handle file{openat(directory.Current(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    struct stat info{};
    if (file.Valid() && fstat(file.Get(), &info) == 0 && S_ISREG(info.st_mode) && info.st_nlink == 1)
    {
        static_cast<void>(futimens(file.Get(), times.data()));
    }
#endif
}

Result<Bytes> ReadFile(const Domain& domain, const StoreAdapter& adapter, const fs::path& subdirectory,
                       const fs::path& name, const std::size_t limit, const std::optional<std::uint64_t> exact = {},
                       const fs::path& lengthOwner = {})
{
    constexpr auto kStage = ErrorStage::kReadRecord;
    const auto path = domain.Directory / subdirectory / name;
    auto ready = Before(adapter, StoreOperation::kRead, path);
    if (!ready)
    {
        return std::unexpected(std::move(ready.error()));
    }
    const auto directory = OpenDirectory(path.parent_path(), kStage);
    if (!directory)
    {
        return std::unexpected(directory.error());
    }
    std::uint64_t size{};
#ifdef _WIN32
    const Handle file{CreateFileW(NativePath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (!file.Valid())
    {
        return std::unexpected(FileError(kStage, path, LastError()));
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(file.Get(), &info) == 0)
    {
        return std::unexpected(FileError(kStage, path, LastError()));
    }
    constexpr auto kUnsupportedAttributes = DWORD{FILE_ATTRIBUTE_DIRECTORY} | DWORD{FILE_ATTRIBUTE_REPARSE_POINT};
    if ((info.dwFileAttributes & kUnsupportedAttributes) != 0 || info.nNumberOfLinks != 1)
    {
        return std::unexpected(InvalidRecord(path, {}, "expected a regular cache file"));
    }
    size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32U) | info.nFileSizeLow;
#else
    const Handle file{openat(directory->Current(), name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    if (!file.Valid())
    {
        const auto error = LastError();
        if (error == std::errc::too_many_symbolic_link_levels)
        {
            // 父目录已通过描述符固定，O_NOFOLLOW 拒绝的是缓存叶节点。
            return std::unexpected(InvalidRecord(path, {}, "expected a regular cache file"));
        }
        return std::unexpected(FileError(kStage, path, error));
    }
    struct stat info{};
    if (fstat(file.Get(), &info) != 0)
    {
        return std::unexpected(FileError(kStage, path, LastError()));
    }
    if (!S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_size < 0)
    {
        return std::unexpected(InvalidRecord(path, {}, "expected a regular cache file"));
    }
    size = static_cast<std::uint64_t>(info.st_size);
#endif
    if (exact && size != *exact)
    {
        return std::unexpected(
            InvalidRecord(lengthOwner.empty() ? path : lengthOwner, {}, "invalid cache file length"));
    }
    if (size > limit)
    {
        return std::unexpected(exact ? ReadBudgetExceeded(path, {})
                                     : InvalidRecord(path, {}, "invalid cache file length"));
    }
    Bytes bytes(static_cast<std::size_t>(size));
    std::span<std::byte> remaining{bytes};
    while (!remaining.empty())
    {
        const auto count = std::min(remaining.size(), kIoChunkBytes);
#ifdef _WIN32
        DWORD received{};
        if (::ReadFile(file.Get(), remaining.data(), static_cast<DWORD>(count), &received, nullptr) == 0)
#else
        const auto received = read(file.Get(), remaining.data(), count);
        if (received < 0 && errno == EINTR)
        {
            continue;
        }
        if (received < 0)
#endif
        {
            return std::unexpected(FileError(kStage, path, LastError()));
        }
        if (received == 0)
        {
            return std::unexpected(InvalidRecord(path, {}, "truncated cache file"));
        }
        remaining = remaining.subspan(static_cast<std::size_t>(received));
    }
    return bytes;
}

std::string TemporaryName()
{
    static std::atomic<std::uint64_t> next{0};
#ifdef _WIN32
    const auto process = GetCurrentProcessId();
#else
    const auto process = getpid();
#endif
    const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::to_string(process) + "-" + std::to_string(tick) + "-" + std::to_string(next.fetch_add(1));
}

std::error_code Unlink(const Directory& directory, const fs::path& name)
{
#ifdef _WIN32
    if (DeleteFileW(NativePath(directory.Path / name).c_str()) == 0)
#else
    if (unlinkat(directory.Current(), name.c_str(), 0) != 0)
#endif
    {
        return LastError();
    }
    return {};
}

std::error_code Rename(const Directory& from, const fs::path& source, const Directory& to, const fs::path& target)
{
#ifdef _WIN32
    if (MoveFileExW(NativePath(from.Path / source).c_str(), NativePath(to.Path / target).c_str(),
                    MOVEFILE_REPLACE_EXISTING) == 0)
#else
    if (renameat(from.Current(), source.c_str(), to.Current(), target.c_str()) != 0)
#endif
    {
        return LastError();
    }
    return {};
}

Result<void> WriteAll(const Handle& file, const fs::path& path, std::span<const std::byte> bytes)
{
    while (!bytes.empty())
    {
        const auto count = std::min(bytes.size(), kIoChunkBytes);
#ifdef _WIN32
        DWORD written{};
        if (WriteFile(file.Get(), bytes.data(), static_cast<DWORD>(count), &written, nullptr) == 0)
#else
        const auto written = write(file.Get(), bytes.data(), count);
        if (written < 0 && errno == EINTR)
        {
            continue;
        }
        if (written < 0)
#endif
        {
            return std::unexpected(FileError(ErrorStage::kWriteRecord, path, LastError()));
        }
        if (written == 0)
        {
            return std::unexpected(Error{.Stage = ErrorStage::kWriteRecord,
                                         .Path = path,
                                         .Key = {},
                                         .Reason = "zero-byte write",
                                         .Code = ErrorCode::kIo});
        }
        bytes = bytes.subspan(static_cast<std::size_t>(written));
    }
    return {};
}

Result<void> AtomicWrite(const Directory& staging, const Directory& destination, const fs::path& name,
                         const std::span<const std::byte> bytes)
{
    const auto temporary = TemporaryName() + ".tmp";
    const auto path = staging.Path / temporary;
#ifdef _WIN32
    Handle file{
        CreateFileW(NativePath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
#else
    Handle file{openat(staging.Current(), temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)};
#endif
    if (!file.Valid())
    {
        return std::unexpected(FileError(ErrorStage::kWriteRecord, path, LastError()));
    }
    auto written = WriteAll(file, path, bytes);
    if (!file.Close() && written)
    {
        written = std::unexpected(FileError(ErrorStage::kWriteRecord, path, LastError()));
    }
    if (written)
    {
        const auto error = Rename(staging, temporary, destination, name);
        if (!error)
        {
            return {};
        }
        written = std::unexpected(FileError(ErrorStage::kWriteRecord, destination.Path / name, error));
    }
    // 保留最初的写入错误，清理失败时由临时区回收处理。
    static_cast<void>(Unlink(staging, temporary));
    return written;
}

void Append(Bytes& bytes, const std::span<const std::byte> part)
{
    bytes.insert(bytes.end(), part.begin(), part.end());
}

template <std::unsigned_integral T>
void AppendNumber(Bytes& bytes, T number)
{
    for (std::size_t index = 0; index < sizeof(T); ++index)
    {
        bytes.push_back(static_cast<std::byte>(number & 0xffU));
        number >>= 8U;
    }
}

void AppendField(Bytes& bytes, const std::span<const std::byte> field)
{
    AppendNumber(bytes, static_cast<std::uint32_t>(field.size()));
    Append(bytes, field);
}

class Reader
{
public:
    explicit Reader(const std::span<const std::byte> input)
        : Remaining{input}
    {
    }

    [[nodiscard]] std::span<const std::byte> Take(const std::size_t count)
    {
        if (count > Remaining.size())
        {
            Failed = true;
            return {};
        }
        auto part = Remaining.first(count);
        Remaining = Remaining.subspan(count);
        return part;
    }

    template <std::unsigned_integral T>
    [[nodiscard]] T Number()
    {
        const auto bytes = Take(sizeof(T));
        T number{};
        unsigned shift = 0;
        for (const auto byte : bytes)
        {
            number |= std::to_integer<T>(byte) << shift;
            shift += 8U;
        }
        return number;
    }

    [[nodiscard]] std::span<const std::byte> Field(const std::size_t limit)
    {
        const auto length = Number<std::uint32_t>();
        if (length > limit)
        {
            Failed = true;
            return {};
        }
        return Take(length);
    }

    [[nodiscard]] bool Finished() const { return !Failed && Remaining.empty(); }

private:
    std::span<const std::byte> Remaining;
    bool Failed{};
};

struct StoredValue
{
    Value ValueData;
    ContentHash Hash;
    std::uint64_t Length{};
    std::span<const std::byte> Metadata;
};

std::string Text(const std::span<const std::byte> bytes)
{
    std::string text;
    text.reserve(bytes.size());
    std::ranges::transform(bytes, std::back_inserter(text),
                           [](const std::byte byte) { return std::to_integer<char>(byte); });
    return text;
}

Result<std::vector<StoredValue>> Decode(const BuildKey& buildKey, const fs::path& path,
                                        const std::span<const std::byte> bytes)
{
    const auto key = buildKey.ToHex();
    Reader record{bytes};
    const auto version = record.Number<std::uint32_t>();
    const auto recordedKey = record.Take(buildKey.Bytes.size());
    const auto digest = record.Take(ContentHash{}.Bytes.size());
    const auto length = record.Number<std::uint64_t>();
    if (length > bytes.size())
    {
        return std::unexpected(InvalidRecord(path, key, "oversized record payload"));
    }
    const auto payload = record.Take(static_cast<std::size_t>(length));
    if (version != kRecordVersion || !record.Finished() || !std::ranges::equal(buildKey.Bytes, recordedKey) ||
        !std::ranges::equal(HashBytes(payload).Bytes, digest))
    {
        return std::unexpected(InvalidRecord(path, key, "invalid record envelope"));
    }

    Reader reader{payload};
    const auto count = reader.Number<std::uint32_t>();
    if (count > kMaxValues)
    {
        return std::unexpected(InvalidRecord(path, key, "unexpected value count"));
    }
    std::vector<StoredValue> stored;
    stored.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index)
    {
        ValueSpec spec{
            .Name = Text(reader.Field(kMaxTextBytes)),
            .Format = Text(reader.Field(kMaxTextBytes)),
            .Version = reader.Number<std::uint32_t>(),
        };
        const auto hashBytes = reader.Take(ContentHash{}.Bytes.size());
        const auto dataLength = reader.Number<std::uint64_t>();
        const auto metadata = reader.Field(kMaxRecordBytes);
        ContentHash hash{};
        std::ranges::copy(hashBytes, hash.Bytes.begin());
        stored.push_back({
            .ValueData = {.Spec = std::move(spec), .Data = {}, .Metadata = {}},
            .Hash = hash,
            .Length = dataLength,
            .Metadata = metadata,
        });
    }
    if (!reader.Finished())
    {
        return std::unexpected(InvalidRecord(path, key, "invalid record value fields"));
    }
    return stored;
}

Bytes Encode(const BuildKey& key, const std::span<const Value> values, const std::span<const ContentHash> hashes)
{
    Bytes payload;
    AppendNumber(payload, static_cast<std::uint32_t>(values.size()));
    auto hash = hashes.begin();
    for (const auto& value : values)
    {
        AppendField(payload, std::as_bytes(std::span{value.Spec.Name}));
        AppendField(payload, std::as_bytes(std::span{value.Spec.Format}));
        AppendNumber(payload, value.Spec.Version);
        Append(payload, hash->Bytes);
        AppendNumber(payload, static_cast<std::uint64_t>(value.Data.size()));
        AppendField(payload, value.Metadata);
        ++hash;
    }
    Bytes record;
    AppendNumber(record, kRecordVersion);
    Append(record, key.Bytes);
    Append(record, HashBytes(payload).Bytes);
    AppendNumber(record, static_cast<std::uint64_t>(payload.size()));
    Append(record, payload);
    return record;
}

Result<void> ValidateSpecs(const Request& request, const std::span<const Value> values)
{
    const auto invalid = [&](std::string reason)
    {
        return std::unexpected(
            Error{.Stage = ErrorStage::kValidate, .Path = {}, .Key = request.Key.ToHex(), .Reason = std::move(reason)});
    };
    if (values.size() != request.ExpectedValues.size() || values.size() > kMaxValues)
    {
        return invalid("unexpected value count");
    }
    std::unordered_set<std::string_view> seen;
    for (const auto& value : values)
    {
        const auto& spec = value.Spec;
        if (spec.Name.empty() || spec.Name.size() > kMaxTextBytes || spec.Format.empty() ||
            spec.Format.size() > kMaxTextBytes || !seen.insert(spec.Name).second ||
            std::ranges::find(request.ExpectedValues, spec) == request.ExpectedValues.end())
        {
            return invalid("unexpected, duplicate or invalid value: " + spec.Name);
        }
    }
    return {};
}
} // namespace

Result<LockHandle> OpenLockFile(const fs::path& lockFile, const bool writable, const bool create)
{
    constexpr auto kStage = ErrorStage::kOpenCache;
    auto directory = OpenDirectory(lockFile.parent_path(), kStage, create);
    if (!directory)
    {
        return std::unexpected(std::move(directory.error()));
    }
#ifdef _WIN32
    const DWORD access = writable ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ;
    Handle file{CreateFileW(NativePath(lockFile).c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            create ? OPEN_ALWAYS : OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
#else
    const int access = writable ? O_RDWR : O_RDONLY;
    const int flags = access | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
    const auto name = lockFile.filename();
    const auto openExisting = [&] { return Handle{openat(directory->Current(), name.c_str(), flags)}; };
    auto file = openExisting();
    if (!file.Valid() && create && errno == ENOENT)
    {
        // Darwin 并发执行 O_CREAT | O_NOFOLLOW 可能返回 ENOENT。独占创建并
        // 重开对手建立的节点，确保成功的进程使用同一个同步文件。
        file = Handle{openat(directory->Current(), name.c_str(), flags | O_CREAT | O_EXCL, 0666)};
        if (!file.Valid() && (errno == EEXIST || errno == ENOENT))
        {
            file = openExisting();
        }
    }
#endif
    if (!file.Valid())
    {
        auto error = FileError(kStage, lockFile, LastError());
        error.Reason = "could not open cache lock: " + error.Reason;
        return std::unexpected(std::move(error));
    }
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(file.Get(), &info) == 0)
#else
    struct stat info{};
    if (fstat(file.Get(), &info) != 0)
#endif
    {
        return std::unexpected(FileError(kStage, lockFile, LastError()));
    }
#ifdef _WIN32
    constexpr auto kUnsupported = DWORD{FILE_ATTRIBUTE_DIRECTORY} | DWORD{FILE_ATTRIBUTE_REPARSE_POINT};
    const bool regular = (info.dwFileAttributes & kUnsupported) == 0 && info.nNumberOfLinks == 1;
#else
    const bool regular = S_ISREG(info.st_mode) && info.st_nlink == 1;
#endif
    if (!regular)
    {
        return std::unexpected(FileError(kStage, lockFile, std::make_error_code(std::errc::invalid_argument)));
    }
    return file.Release();
}

Result<void> ValidateValues(const Request& request, const std::span<const Value> values, std::size_t maxResultBytes)
{
    auto specs = ValidateSpecs(request, values);
    if (!specs)
    {
        return specs;
    }
    constexpr auto kEnvelopeBytes =
        (sizeof(std::uint32_t) * 2) + BuildKey{}.Bytes.size() + ContentHash{}.Bytes.size() + sizeof(std::uint64_t);
    constexpr auto kValueHeaderBytes = (sizeof(std::uint32_t) * 4) + ContentHash{}.Bytes.size() + sizeof(std::uint64_t);
    std::size_t recordSpace = kMaxRecordBytes - kEnvelopeBytes;
    for (const auto& value : values)
    {
        const auto headerBytes = kValueHeaderBytes + value.Spec.Name.size() + value.Spec.Format.size();
        if (headerBytes > recordSpace || value.Metadata.size() > recordSpace - headerBytes ||
            value.Data.size() > maxResultBytes || value.Metadata.size() > maxResultBytes - value.Data.size())
        {
            return std::unexpected(Error{.Stage = ErrorStage::kValidate,
                                         .Path = {},
                                         .Key = request.Key.ToHex(),
                                         .Reason = "oversized cache result"});
        }
        recordSpace -= headerBytes + value.Metadata.size();
        maxResultBytes -= value.Data.size() + value.Metadata.size();
    }
    return request.Validate ? request.Validate(values) : Result<void>{};
}

bool DigestName(const std::string_view name)
{
    return name.size() == BuildKey{}.Bytes.size() * 2 && name.find_first_not_of(kHexDigits) == std::string_view::npos;
}

RecordStore::RecordStore(Domain domain, StoreAdapter adapter)
    : CacheDomain{std::move(domain)}
    , Adapter{std::move(adapter)}
{
}

Result<void> RecordStore::CheckLayout() const
{
    const auto& directory = CacheDomain.Directory;
    if (!CacheDomain.Root.is_absolute() || !directory.is_absolute() || directory != directory.lexically_normal() ||
        directory == directory.root_path())
    {
        return std::unexpected(Error{
            .Stage = ErrorStage::kOpenCache, .Path = directory, .Key = {}, .Reason = "invalid cache domain path"});
    }
    for (const auto& child : {kRecords, kContent, kTemporary, kQuarantine, kLocks})
    {
        const auto opened = OpenDirectory(directory / child, ErrorStage::kOpenCache);
        if (!opened && opened.error().Code != ErrorCode::kNotFound)
        {
            return std::unexpected(opened.error());
        }
    }
    return {};
}

Result<WriteAccess> RecordStore::BeginWrite(const BuildKey& key) const
{
    const auto hex = key.ToHex();
    const auto lockDirectory = CacheDomain.Directory / kLocks;
    const auto keyFile = lockDirectory / ("key-" + hex);
    const auto roundFile = lockDirectory / ("waiters-" + hex);
    auto registration = LockIndex(LockMode::kExclusive);
    if (!registration)
    {
        return std::unexpected(std::move(registration.error()));
    }
    auto writer = Acquire(keyFile, LockMode::kTryExclusive);
    Guard waiting;
    if (writer)
    {
        auto drained = Acquire(roundFile, LockMode::kTryExclusive);
        if (!drained && drained.error().Code != ErrorCode::kBusy)
        {
            return std::unexpected(std::move(drained.error()));
        }
        if (drained)
        {
            const auto directory = OpenDirectory(lockDirectory, ErrorStage::kWriteRecord);
            if (!directory)
            {
                return std::unexpected(directory.error());
            }
            const auto error = Unlink(*directory, "failure-" + hex);
            if (error && error != std::errc::no_such_file_or_directory)
            {
                return std::unexpected(FileError(ErrorStage::kWriteRecord, lockDirectory / ("failure-" + hex), error));
            }
            return WriteAccess{.Writer = std::move(*writer), .Failed = {}};
        }
    }
    else
    {
        if (writer.error().Code != ErrorCode::kBusy)
        {
            return std::unexpected(std::move(writer.error()));
        }
        // 在放开登记锁之前加入当前轮次，防止新调用清除本轮失败。
        auto registered = Acquire(roundFile, LockMode::kShared);
        if (!registered)
        {
            return std::unexpected(std::move(registered.error()));
        }
        waiting = std::move(*registered);
        *registration = {};
        Reached(Checkpoint::kKeyContended, key);
        writer = Acquire(keyFile, LockMode::kExclusive);
        if (!writer)
        {
            return std::unexpected(std::move(writer.error()));
        }
    }
    auto failure = CheckFailure(key);
    if (!failure)
    {
        return std::unexpected(std::move(failure.error()));
    }
    return WriteAccess{.Writer = std::move(*writer), .Failed = std::move(*failure)};
}

Result<void> RecordStore::SaveFailure(const BuildKey& key, const Error& failure) const
{
    const auto directory = OpenDirectory(CacheDomain.Directory / kLocks, ErrorStage::kWriteRecord);
    if (!directory)
    {
        return std::unexpected(directory.error());
    }
    const auto& path = failure.Path.native();
    constexpr auto kHeaderBytes = 2 + sizeof(std::uint32_t) * 3;
    constexpr auto kLimit = kMaxRecordBytes - kHeaderBytes;
    const auto name = "failure-" + key.ToHex();
    if (path.size() > kLimit / sizeof(fs::path::value_type))
    {
        return std::unexpected(FileError(ErrorStage::kWriteRecord, directory->Path / name,
                                         std::make_error_code(std::errc::value_too_large)));
    }
    const auto pathBytes = std::as_bytes(std::span{path});
    if (failure.Key.size() > kLimit - pathBytes.size() ||
        failure.Reason.size() > kLimit - pathBytes.size() - failure.Key.size())
    {
        return std::unexpected(FileError(ErrorStage::kWriteRecord, directory->Path / name,
                                         std::make_error_code(std::errc::value_too_large)));
    }
    auto bytes = Bytes{static_cast<std::byte>(failure.Stage), static_cast<std::byte>(failure.Code)};
    AppendField(bytes, pathBytes);
    AppendField(bytes, std::as_bytes(std::span{failure.Key}));
    AppendField(bytes, std::as_bytes(std::span{failure.Reason}));
    return AtomicWrite(*directory, *directory, name, bytes);
}

Result<std::optional<Error>> RecordStore::CheckFailure(const BuildKey& key) const
{
    const auto name = "failure-" + key.ToHex();
    auto bytes = ReadFile(CacheDomain, {}, kLocks, name, kMaxRecordBytes);
    if (!bytes)
    {
        if (bytes.error().Code == ErrorCode::kNotFound)
        {
            return {};
        }
        return std::unexpected(std::move(bytes.error()));
    }
    Reader input{*bytes};
    const auto stage = input.Number<std::uint8_t>();
    const auto code = input.Number<std::uint8_t>();
    const auto path = input.Field(kMaxRecordBytes);
    const auto failedKey = input.Field(kMaxRecordBytes);
    const auto reason = input.Field(kMaxRecordBytes);
    if (!input.Finished() || stage > static_cast<std::uint8_t>(ErrorStage::kWriteRecord) ||
        code > static_cast<std::uint8_t>(ErrorCode::kValidationUnavailable) ||
        path.size() % sizeof(fs::path::value_type) != 0)
    {
        return std::unexpected(
            InvalidRecord(CacheDomain.Directory / kLocks / name, key.ToHex(), "invalid cached failure"));
    }
    // 错误信息仅在同一宿主的锁域内共享，路径保留原生编码。
    fs::path::string_type text(path.size() / sizeof(fs::path::value_type), fs::path::value_type{});
    std::ranges::copy(path, std::as_writable_bytes(std::span{text}).begin());
    return Error{
        .Stage = static_cast<ErrorStage>(stage),
        .Path = fs::path{std::move(text)},
        .Key = Text(failedKey),
        .Reason = Text(reason),
        .Code = static_cast<ErrorCode>(code),
    };
}

Result<Guard> RecordStore::LockIndex(const LockMode mode, const bool create) const
{
    return Acquire(CacheDomain.Directory / kLocks / "index", mode, create);
}

Result<Guard> RecordStore::LockObject(const std::string_view hash, const LockMode mode, const bool create) const
{
    return Acquire(CacheDomain.Directory / kLocks / ("object-" + std::string{hash}), mode, create);
}

Result<Guard> RecordStore::LockLease(const std::string_view hash, const LockMode mode, const bool create) const
{
    return Acquire(CacheDomain.Directory / kLocks / ("lease-" + std::string{hash}), mode, create);
}

Result<Guard> RecordStore::LockTemporary(const LockMode mode) const
{
    return Acquire(CacheDomain.Directory / kLocks / "temporary", mode);
}

Result<Guard> RecordStore::LockCleanup() const
{
    return Acquire(CacheDomain.Directory / kLocks / "cleanup", LockMode::kTryExclusive);
}

Result<std::vector<CacheFile>> RecordStore::Files(const CacheArea area, const bool measureAllocated) const
{
    const auto path = CacheDomain.Directory / kAreaNames.at(static_cast<std::size_t>(area));
    constexpr auto kStage = ErrorStage::kReadRecord;
    const auto directory = OpenDirectory(path, kStage);
    std::vector<CacheFile> files;
    if (!directory)
    {
        if (directory.error().Code == ErrorCode::kNotFound)
        {
            return files;
        }
        return std::unexpected(directory.error());
    }
    std::error_code error;
    for (fs::directory_iterator entry(FileSystemPath(path), error), end; !error && entry != end; entry.increment(error))
    {
        const auto node = entry->path();
        const auto status = entry->symlink_status(error);
        if (!error && fs::is_regular_file(status))
        {
            const auto size = entry->file_size(error);
            const auto access = error ? fs::file_time_type{} : entry->last_write_time(error);
            if (!error)
            {
                const auto name = node.filename().native();
                if (std::ranges::all_of(name, [](const auto ch) { return ch >= ' ' && ch <= '~'; }))
                {
                    const auto allocated =
                        measureAllocated ? AllocatedBytes(*directory, node.filename()) : Result<std::uint64_t>{0};
                    if (!allocated)
                    {
                        if (allocated.error().Code == ErrorCode::kNotFound)
                        {
                            continue;
                        }
                        return std::unexpected(allocated.error());
                    }
                    files.push_back({.Name = node.filename().string(),
                                     .Size = size,
                                     .AllocatedBytes = *allocated,
                                     .Access = access});
                }
            }
        }
        // 安装和隔离允许并行改动非记录目录。
        if (error == std::errc::no_such_file_or_directory)
        {
            error.clear();
        }
    }
    if (error)
    {
        return std::unexpected(FileError(kStage, path, error));
    }
    return files;
}

Result<std::vector<std::string>> RecordStore::References(const std::string_view name) const
{
    std::vector<std::string> references;
    BuildKey key{};
    auto digits = name.begin();
    for (auto& byte : key.Bytes)
    {
        const auto high = kHexDigits.find(*digits++);
        const auto low = kHexDigits.find(*digits++);
        byte = static_cast<std::byte>((high << 4U) | low);
    }
    const auto bytes = ReadFile(CacheDomain, Adapter, kRecords, name, kMaxRecordBytes);
    if (!bytes)
    {
        if (bytes.error().Code == ErrorCode::kCorrupt)
        {
            return references;
        }
        return std::unexpected(bytes.error());
    }
    const auto values = Decode(key, CacheDomain.Directory / kRecords / name, *bytes);
    if (values)
    {
        references.reserve(values->size());
        for (const auto& value : *values)
        {
            references.push_back(value.Hash.ToHex());
        }
    }
    return references;
}

Result<std::optional<CacheFile>> RecordStore::FindFile(const CacheArea area, const std::string_view name) const
{
    constexpr auto kStage = ErrorStage::kReadRecord;
    const auto path = CacheDomain.Directory / kAreaNames.at(static_cast<std::size_t>(area)) / name;
    const auto directory = OpenDirectory(path.parent_path(), kStage);
    if (!directory)
    {
        if (directory.error().Code == ErrorCode::kNotFound)
        {
            return std::nullopt;
        }
        return std::unexpected(directory.error());
    }
    std::error_code error;
    const auto query = FileSystemPath(path);
    const auto status = fs::symlink_status(query, error);
    if (error == std::errc::no_such_file_or_directory || (!error && !fs::is_regular_file(status)))
    {
        return std::nullopt;
    }
    const auto size = error ? 0 : fs::file_size(query, error);
    const auto access = error ? fs::file_time_type{} : fs::last_write_time(query, error);
    if (error)
    {
        return std::unexpected(FileError(kStage, path, error));
    }
    return CacheFile{.Name = std::string{name}, .Size = size, .Access = access};
}

Result<bool> RecordStore::RemoveFile(const CacheArea area, const std::string_view name) const
{
    constexpr auto kStage = ErrorStage::kWriteRecord;
    const auto path = CacheDomain.Directory / kAreaNames.at(static_cast<std::size_t>(area)) / name;
    const auto directory = OpenDirectory(path.parent_path(), kStage);
    if (!directory)
    {
        if (directory.error().Code == ErrorCode::kNotFound)
        {
            return false;
        }
        return std::unexpected(directory.error());
    }
    const auto ready = Before(Adapter, StoreOperation::kRemove, path);
    if (!ready)
    {
        return std::unexpected(ready.error());
    }
    const auto error = Unlink(*directory, name);
    if (error == std::errc::no_such_file_or_directory)
    {
        return false;
    }
    if (error)
    {
        return std::unexpected(FileError(kStage, path, error));
    }
    return true;
}

Result<std::uint64_t> RecordStore::AvailableSpace() const
{
    std::error_code error;
    const auto available = Space(error).available;
    if (error)
    {
        return std::unexpected(FileError(ErrorStage::kWriteRecord, CacheDomain.Directory, error));
    }
    return available;
}

void RecordStore::Degraded(const Error& error)
{
    const std::scoped_lock lock{Counters.DegradationMutex};
    ++Counters.Degradations;
    Counters.LastDegradation = error;
}

void RecordStore::Reached(const Checkpoint point, const BuildKey& key) const { Adapter.Observer.Reached(point, key); }

Result<StoredResult> RecordStore::Read(const Request& request, const std::size_t maxResultBytes,
                                       const bool readOnly) const
{
    const auto key = request.Key.ToHex();
    const auto path = CacheDomain.Directory / kRecords / key;
    const auto snapshot = [&] -> Result<Bytes>
    {
        auto conflict = CheckConflict(request.Key);
        if (!conflict)
        {
            return std::unexpected(std::move(conflict.error()));
        }
        auto record = ReadFile(CacheDomain, Adapter, kRecords, key, kMaxRecordBytes);
        if (!record)
        {
            record.error().Key = key;
        }
        return record;
    };

    const auto indexFailure = [&](Error error)
    {
        // 只检查冲突标记。读取缓存记录仍需先取得索引锁。
        auto conflict = CheckConflict(request.Key);
        return std::unexpected(conflict ? std::move(error) : std::move(conflict.error()));
    };

    for (;;)
    {
        auto bytes = [&] -> Result<Bytes>
        {
            auto index = LockIndex(LockMode::kShared, !readOnly);
            if (index)
            {
                return snapshot();
            }
            return indexFailure(std::move(index.error()));
        }();
        if (!bytes)
        {
            return std::unexpected(std::move(bytes.error()));
        }
        auto stored = Decode(request.Key, path, *bytes);
        if (!stored)
        {
            return std::unexpected(std::move(stored.error()));
        }
        std::vector<std::string> names;
        names.reserve(stored->size());
        for (const auto& item : *stored)
        {
            names.push_back(item.Hash.ToHex());
        }
        std::ranges::sort(names);
        names.erase(std::ranges::unique(names).begin(), names.end());

        // 安装锁与回收器协调，租约在释放安装锁后继续固定对象。
        std::vector<Guard> objects;
        objects.reserve(names.size());
        for (const auto& name : names)
        {
            auto guard = LockObject(name, LockMode::kShared, !readOnly);
            if (!guard)
            {
                return std::unexpected(std::move(guard.error()));
            }
            objects.push_back(std::move(*guard));
        }
        auto index = LockIndex(LockMode::kShared, !readOnly);
        if (!index)
        {
            return indexFailure(std::move(index.error()));
        }
        auto current = snapshot();
        if (!current)
        {
            if (current.error().Code == ErrorCode::kNotFound)
            {
                continue;
            }
            return std::unexpected(std::move(current.error()));
        }
        if (*current != *bytes)
        {
            continue;
        }
        auto protection = std::make_shared<ObjectProtection>();
        protection->Leases.reserve(names.size());
        for (const auto& name : names)
        {
            auto guard = LockLease(name, LockMode::kShared, !readOnly);
            if (!guard)
            {
                return std::unexpected(std::move(guard.error()));
            }
            protection->Leases.push_back(std::move(*guard));
        }
        if (!readOnly)
        {
            const auto directory = OpenDirectory(path.parent_path(), ErrorStage::kReadRecord);
            if (directory)
            {
                TouchRecord(*directory, key, Now());
            }
        }
        *index = {};
        objects.clear();

        std::vector<Value> values;
        values.reserve(stored->size());
        for (auto& item : *stored)
        {
            values.push_back(std::move(item.ValueData));
        }
        auto specs = ValidateSpecs(request, values);
        if (!specs)
        {
            return std::unexpected(InvalidRecord(path, key, std::move(specs.error().Reason)));
        }
        auto value = values.begin();
        auto remaining = maxResultBytes;
        for (const auto& item : *stored)
        {
            if (item.Metadata.size() > remaining)
            {
                return std::unexpected(ReadBudgetExceeded(path, key));
            }
            remaining -= item.Metadata.size();
            const auto name = item.Hash.ToHex();
            // 长度声明来自记录。单凭长度不符无法判定共享对象已损坏。
            auto data = ReadFile(CacheDomain, Adapter, kContent, name, remaining, item.Length, path);
            if (!data)
            {
                data.error().Key = key;
                if (data.error().Code == ErrorCode::kNotFound)
                {
                    data.error().Code = ErrorCode::kCorrupt;
                }
                return std::unexpected(std::move(data.error()));
            }
            if (HashBytes(*data) != item.Hash)
            {
                return std::unexpected(
                    InvalidRecord(CacheDomain.Directory / kContent / name, key, "content digest mismatch"));
            }
            remaining -= data->size();
            value->Data = std::move(*data);
            value->Metadata.assign(item.Metadata.begin(), item.Metadata.end());
            ++value;
        }
        auto valid = ValidateValues(request, values, maxResultBytes);
        if (!valid)
        {
            if (valid.error().Code == ErrorCode::kValidationUnavailable)
            {
                return std::unexpected(std::move(valid.error()));
            }
            return std::unexpected(InvalidRecord(path, key, std::move(valid.error().Reason)));
        }
        return StoredResult{.Values = std::move(values), .Protection = std::move(protection)};
    }
}

Result<std::shared_ptr<ObjectProtection>> RecordStore::Commit(const Request& request,
                                                              const std::span<const Value> values,
                                                              const std::uint64_t minFreeBytes,
                                                              CommitPressure* const pressure)
{
    if (pressure != nullptr)
    {
        pressure->TargetFreeBytes = 0;
    }
    const auto key = request.Key.ToHex();
    const auto recordPath = CacheDomain.Directory / kRecords / key;
    auto ready = Before(Adapter, StoreOperation::kWrite, recordPath);
    if (!ready)
    {
        return std::unexpected(std::move(ready.error()));
    }
    const auto stage = ErrorStage::kWriteRecord;
    auto protection = std::make_shared<ObjectProtection>();
    const auto protect = [&](const std::string_view name) -> Result<void>
    {
        auto lease = LockLease(name, LockMode::kShared);
        if (!lease)
        {
            return std::unexpected(std::move(lease.error()));
        }
        protection->Leases.push_back(std::move(*lease));
        return {};
    };
    const auto checkSpace = [&](const std::uint64_t bytes) -> Result<void>
    {
        const auto available = AvailableSpace();
        if (!available)
        {
            return std::unexpected(available.error());
        }
        if (*available < minFreeBytes || bytes > *available - minFreeBytes)
        {
            if (pressure != nullptr && bytes <= std::numeric_limits<std::uint64_t>::max() - minFreeBytes)
            {
                pressure->TargetFreeBytes = minFreeBytes + bytes;
                pressure->Protection = protection;
            }
            return std::unexpected(Error{
                .Stage = stage,
                .Path = recordPath,
                .Key = key,
                .Reason = "cache free space reserve would be exceeded",
                .Code = ErrorCode::kBudgetExceeded,
            });
        }
        return {};
    };
    auto records = OpenDirectory(recordPath.parent_path(), stage, true);
    auto content = OpenDirectory(CacheDomain.Directory / kContent, stage, true);
    auto temporary = OpenDirectory(CacheDomain.Directory / kTemporary, stage, true);
    auto quarantine = OpenDirectory(CacheDomain.Directory / kQuarantine, stage, true);
    for (const auto* folder : {&records, &content, &temporary, &quarantine})
    {
        if (!*folder)
        {
            return std::unexpected(folder->error());
        }
    }

    enum class Installation : std::uint8_t
    {
        kReuse,
        kNew,
        kReplace,
    };
    struct Entry
    {
        std::string Name;
        std::size_t Index{};
        Installation Required{Installation::kReuse};
    };
    std::vector<ContentHash> hashes;
    std::vector<Entry> entries;
    hashes.reserve(values.size());
    entries.reserve(values.size());
    std::size_t index = 0;
    for (const auto& value : values)
    {
        hashes.push_back(HashBytes(value.Data));
        entries.push_back({.Name = hashes.back().ToHex(), .Index = index});
        ++index;
    }
    std::ranges::sort(entries, {}, &Entry::Name);
    entries.erase(std::ranges::unique(entries, {}, &Entry::Name).begin(), entries.end());

    // 全部写保护先于首次安装，按摘要顺序持有至发布和租约建立。
    std::vector<Guard> objects;
    objects.reserve(entries.size());
    for (const auto& entry : entries)
    {
        auto object = LockObject(entry.Name, LockMode::kExclusive);
        if (!object)
        {
            return std::unexpected(std::move(object.error()));
        }
        objects.push_back(std::move(*object));
    }
    // 重试取得安装锁后才释放回收期间保留的租约，避免复用对象出现无保护间隙。
    if (pressure != nullptr)
    {
        pressure->Protection.reset();
    }
    protection->Leases.reserve(entries.size());

    const auto bytes = Encode(request.Key, values, hashes);
    std::uint64_t pendingBytes = bytes.size();
    for (auto& [name, valueIndex, required] : entries)
    {
        const auto& value = values.subspan(valueIndex, 1).front();
        const auto& hash = hashes.at(valueIndex);
        const auto existing = ReadFile(CacheDomain, Adapter, kContent, name, value.Data.size(), value.Data.size());
        if (existing && HashBytes(*existing) == hash)
        {
            auto protectedObject = protect(name);
            if (!protectedObject)
            {
                return std::unexpected(std::move(protectedObject.error()));
            }
            continue;
        }
        if (!existing && existing.error().Code != ErrorCode::kCorrupt && existing.error().Code != ErrorCode::kNotFound)
        {
            return std::unexpected(existing.error());
        }
        required =
            !existing && existing.error().Code == ErrorCode::kNotFound ? Installation::kNew : Installation::kReplace;
        pendingBytes += value.Data.size();
    }
    auto space = checkSpace(pendingBytes);
    if (!space)
    {
        return std::unexpected(space.error());
    }

    for (const auto& [name, valueIndex, required] : entries)
    {
        const auto& value = values.subspan(valueIndex, 1).front();
        if (required == Installation::kReuse)
        {
            Counters.ReusedObjectBytes += value.Data.size();
            continue;
        }
        auto replacement = LockLease(name, LockMode::kTryExclusive);
        if (!replacement)
        {
            return std::unexpected(std::move(replacement.error()));
        }
        const auto path = content->Path / name;
        ready = Before(Adapter, StoreOperation::kWrite, path);
        if (!ready)
        {
            return std::unexpected(std::move(ready.error()));
        }
        space = checkSpace(pendingBytes);
        if (!space)
        {
            return std::unexpected(space.error());
        }
        if (required == Installation::kReplace)
        {
            const auto error = Rename(*content, name, *quarantine, name + "-" + TemporaryName());
            if (error && error != std::errc::no_such_file_or_directory)
            {
                return std::unexpected(FileError(stage, path, error));
            }
        }
        {
            auto staging = LockTemporary(LockMode::kShared);
            if (!staging)
            {
                return std::unexpected(staging.error());
            }
            auto written = AtomicWrite(*temporary, *content, name, value.Data);
            if (!written)
            {
                return std::unexpected(std::move(written.error()));
            }
        }
        Counters.NewObjectBytes += value.Data.size();
        pendingBytes -= value.Data.size();
        *replacement = {};
        auto protectedObject = protect(name);
        if (!protectedObject)
        {
            return std::unexpected(std::move(protectedObject.error()));
        }
        Reached(Checkpoint::kObjectInstalled, request.Key);
    }
    Reached(Checkpoint::kBeforePublish, request.Key);

    // 全部结果已有读租约，发布完成后才释放安装锁。
    auto indexLock = LockIndex(LockMode::kExclusive);
    if (!indexLock)
    {
        return std::unexpected(std::move(indexLock.error()));
    }
    auto conflict = CheckConflict(request.Key);
    if (!conflict)
    {
        return std::unexpected(std::move(conflict.error()));
    }
    space = checkSpace(pendingBytes);
    if (!space)
    {
        return std::unexpected(space.error());
    }
    auto published = AtomicWrite(*records, *records, key, bytes);
    if (!published)
    {
        return std::unexpected(std::move(published.error()));
    }
    TouchRecord(*records, key, Now());
    return protection;
}

Result<void> RecordStore::CheckConflict(const BuildKey& key) const
{
    const auto hex = key.ToHex();
    const auto name = hex + ".conflict";
    const auto path = CacheDomain.Directory / kQuarantine / name;
    const auto blocked = [&](const fs::path& marker) -> Result<void>
    {
        return std::unexpected(Error{
            .Stage = ErrorStage::kValidate,
            .Path = marker,
            .Key = hex,
            .Reason = "cache key is blocked",
            .Code = ErrorCode::kConflict,
        });
    };
    {
        auto& conflicts = ProcessConflicts();
        const std::scoped_lock lock{conflicts.Mutex};
        if (conflicts.Paths.contains(path))
        {
            return blocked(path);
        }
    }
    // 冲突标志只检查存在性，避免读取其内容。
    std::optional<Error> readFailure;
    for (const auto* directory : {kQuarantine, kRecords})
    {
        auto entry = ReadFile(CacheDomain, {}, directory, name, 0);
        if (entry || entry.error().Code == ErrorCode::kCorrupt)
        {
            return blocked(CacheDomain.Directory / directory / name);
        }
        if (entry.error().Code != ErrorCode::kNotFound && !readFailure)
        {
            readFailure = std::move(entry.error());
        }
    }
    if (readFailure)
    {
        return std::unexpected(std::move(*readFailure));
    }
    return {};
}

Result<void> RecordStore::Block(const BuildKey& key)
{
    constexpr auto kStage = ErrorStage::kWriteRecord;
    const auto hex = key.ToHex();
    const auto name = hex + ".conflict";
    const auto path = CacheDomain.Directory / kQuarantine / name;
    {
        auto& conflicts = ProcessConflicts();
        const std::scoped_lock lock{conflicts.Mutex};
        conflicts.Paths.insert(path);
    }
    auto index = LockIndex(LockMode::kExclusive);
    if (!index)
    {
        return std::unexpected(std::move(index.error()));
    }
    const auto quarantine = OpenDirectory(path.parent_path(), kStage, true);
    auto written =
        quarantine ? Before(Adapter, StoreOperation::kWrite, path) : Result<void>{std::unexpected(quarantine.error())};
    if (written)
    {
        written = AtomicWrite(*quarantine, *quarantine, name, {});
    }
    if (written)
    {
        return {};
    }

    // 隔离目录也无法接收重命名时，在记录目录内原子迁移。
    const auto record = CacheDomain.Directory / kRecords / hex;
    const auto moved = [&] -> Result<void>
    {
        auto ready = Before(Adapter, StoreOperation::kRemove, record);
        if (!ready)
        {
            return ready;
        }
        const auto records = OpenDirectory(record.parent_path(), kStage);
        if (!records)
        {
            return std::unexpected(records.error());
        }
        const auto moveTo = [&](const Directory& destination) -> Result<void>
        {
            const auto target = destination.Path / name;
            auto readyToMove = Before(Adapter, StoreOperation::kMove, target);
            if (!readyToMove)
            {
                return readyToMove;
            }
            const auto error = Rename(*records, hex, destination, name);
            if (error)
            {
                return std::unexpected(FileError(kStage, target, error));
            }
            return {};
        };
        if (quarantine)
        {
            const auto movedToQuarantine = moveTo(*quarantine);
            if (movedToQuarantine)
            {
                return {};
            }
            written.error().Reason += "; quarantine move failed: " + movedToQuarantine.error().Reason;
        }
        return moveTo(*records);
    }();
    if (!moved)
    {
        written.error().Reason += "; record fallback failed: " + moved.error().Reason;
        return written;
    }
    return {};
}

Result<void> RecordStore::Remove(const BuildKey& key) const
{
    auto index = LockIndex(LockMode::kExclusive);
    if (!index)
    {
        return std::unexpected(std::move(index.error()));
    }
    const auto name = key.ToHex();
    const auto path = CacheDomain.Directory / kRecords / name;
    auto ready = Before(Adapter, StoreOperation::kRemove, path);
    if (!ready)
    {
        return ready;
    }
    const auto directory = OpenDirectory(path.parent_path(), ErrorStage::kWriteRecord);
    if (!directory)
    {
        if (directory.error().Code == ErrorCode::kNotFound)
        {
            return {};
        }
        return std::unexpected(directory.error());
    }
    const auto error = Unlink(*directory, name);
    if (error && error != std::errc::no_such_file_or_directory)
    {
        return std::unexpected(FileError(ErrorStage::kWriteRecord, path, error));
    }
    return {};
}

Result<void> RecordStore::Quarantine(const BuildKey& key) const
{
    constexpr auto kStage = ErrorStage::kWriteRecord;
    auto index = LockIndex(LockMode::kExclusive);
    if (!index)
    {
        return std::unexpected(std::move(index.error()));
    }
    const auto quarantine = OpenDirectory(CacheDomain.Directory / kQuarantine, kStage, true);
    if (!quarantine)
    {
        return std::unexpected(quarantine.error());
    }

    // 对象可能仍被其他键或进程使用。安装时复查并在独占租约内隔离。
    const auto name = key.ToHex();
    const auto path = CacheDomain.Directory / kRecords / name;
    auto ready = Before(Adapter, StoreOperation::kRemove, path);
    if (!ready)
    {
        return ready;
    }
    const auto from = OpenDirectory(path.parent_path(), kStage);
    if (!from)
    {
        if (from.error().Code == ErrorCode::kNotFound)
        {
            return {};
        }
        return std::unexpected(from.error());
    }
    const auto error = Rename(*from, name, *quarantine, name + "-" + TemporaryName());
    if (error && error != std::errc::no_such_file_or_directory)
    {
        return std::unexpected(FileError(kStage, path, error));
    }
    return {};
}

fs::space_info RecordStore::Space(std::error_code& error) const
{
    if (Adapter.Space)
    {
        return Adapter.Space(CacheDomain.Directory, error);
    }
    auto path = CacheDomain.Directory;
    while (true)
    {
        const auto space = fs::space(path, error);
        if (error != std::errc::no_such_file_or_directory || path == path.root_path())
        {
            return space;
        }
        path = path.parent_path();
    }
}

std::chrono::system_clock::time_point RecordStore::Now() const
{
    return Adapter.Now ? Adapter.Now() : std::chrono::system_clock::now();
}
} // namespace pg::ddc::detail
