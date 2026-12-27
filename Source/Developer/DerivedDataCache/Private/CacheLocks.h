#pragma once

#include "DerivedDataKey.h"

#include <cstdint>
#include <filesystem>

namespace pg::ddc::detail
{
enum class LockMode : std::uint8_t
{
    kShared,
    kExclusive,
    kTryExclusive,
};

#ifdef _WIN32
using LockHandle = void*;
inline constexpr LockHandle kInvalidLockHandle = nullptr;
#else
using LockHandle = int;
inline constexpr LockHandle kInvalidLockHandle = -1;
#endif

class Guard
{
public:
    Guard() = default;
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;
    Guard(Guard&& other) noexcept;
    Guard& operator=(Guard&& other) noexcept;
    ~Guard();

private:
    friend Result<Guard> Acquire(const std::filesystem::path& lockFile, LockMode mode, bool create);

    explicit Guard(LockHandle handle);
    void Close();

    LockHandle Handle{kInvalidLockHandle};
};

// 锁文件是稳定的同步节点，回收器不得删除。只读调用打开现有节点。
[[nodiscard]] Result<Guard> Acquire(const std::filesystem::path& lockFile, LockMode mode, bool create = true);
[[nodiscard]] Result<LockHandle> OpenLockFile(const std::filesystem::path& lockFile, bool writable, bool create);
} // namespace pg::ddc::detail
