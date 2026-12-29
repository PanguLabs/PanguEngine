#pragma once

#include <Error.h>
#include <cstdint>

namespace pg::task
{
inline constexpr auto kTaskErrorDomain = ErrorDomainId::Constant<0x70672e7461736b00ULL>();

enum class TaskError : std::uint8_t
{
    kInvalidDescription = 1,
    kClosed,
    kCapacityExhausted,
    kBusy,
    kWrongThread,
    kCancelled,
    kInvalidHandle,
    kReentrant,
    kNoProgress,
    kTimedOut,
};

[[nodiscard]] constexpr Error MakeTaskError(TaskError code) noexcept
{
    return {kTaskErrorDomain, static_cast<std::uint32_t>(code)};
}
} // namespace pg::task
