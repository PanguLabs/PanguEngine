#include "CacheLocks.h"

#include "DerivedDataKey.h"

#include <expected>
#include <filesystem>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace pg::ddc::detail
{
Guard::Guard(LockHandle handle)
    : Handle{handle}
{
}

Guard::Guard(Guard&& other) noexcept
    : Guard{std::exchange(other.Handle, kInvalidLockHandle)}
{
}

Guard& Guard::operator=(Guard&& other) noexcept
{
    if (this != &other)
    {
        Close();
        Handle = std::exchange(other.Handle, kInvalidLockHandle);
    }
    return *this;
}

Guard::~Guard() { Close(); }

void Guard::Close()
{
    if (Handle == kInvalidLockHandle)
    {
        return;
    }
#ifdef _WIN32
    OVERLAPPED range{};
    UnlockFileEx(Handle, 0, 1, 0, &range);
    CloseHandle(Handle);
#else
    close(Handle);
#endif
    Handle = kInvalidLockHandle;
}

Result<Guard> Acquire(const std::filesystem::path& lockFile, const LockMode mode, const bool create)
{
    auto handle = OpenLockFile(lockFile, create || mode != LockMode::kShared, create);
    if (!handle)
    {
        return std::unexpected(std::move(handle.error()));
    }
    Guard guard{*handle};
    bool busy = false;
    std::error_code error;
#ifdef _WIN32
    OVERLAPPED range{};
    DWORD flags = mode == LockMode::kShared ? 0 : LOCKFILE_EXCLUSIVE_LOCK;
    if (mode == LockMode::kTryExclusive)
    {
        flags |= LOCKFILE_FAIL_IMMEDIATELY;
    }
    if (LockFileEx(*handle, flags, 0, 1, 0, &range) == 0)
    {
        const auto last = GetLastError();
        busy = last == ERROR_LOCK_VIOLATION;
        error = {static_cast<int>(last), std::system_category()};
    }
#else
    // 独立 open 的文件描述符各自持锁，同进程线程也会竞争。
    int operation = mode == LockMode::kShared ? LOCK_SH : LOCK_EX;
    if (mode == LockMode::kTryExclusive)
    {
        operation |= LOCK_NB;
    }
    while (flock(*handle, operation) != 0)
    {
        if (errno != EINTR)
        {
            busy = errno == EWOULDBLOCK;
            error = {errno, std::generic_category()};
            break;
        }
    }
#endif
    if (error)
    {
        return std::unexpected(Error{
            .Stage = ErrorStage::kOpenCache,
            .Path = lockFile,
            .Key = {},
            .Reason = "could not acquire cache lock: " + error.message(),
            .Code = busy ? ErrorCode::kBusy : ErrorCode::kIo,
        });
    }
    return guard;
}
} // namespace pg::ddc::detail
