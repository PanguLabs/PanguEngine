#pragma once

#include <Error.h>
#include <cstdint>

namespace pg::asset
{
inline constexpr auto kAssetErrorDomain = ErrorDomainId::Constant<0x70672e6173736574ULL>();

enum class AssetError : std::uint8_t
{
    kInvalidSource = 1,
    kMissingProvider,
    kUnknownChunk,
    kReadFailed,
    kLimitExceeded,
    kCapacityExhausted,
    kTypeMismatch,
    kInvalidHandle,
    kBusy,
    kClosed,
    kUnknownProduct,
    kNotInstalled,
    kMissingLoader,
    kDependencyCycle,
    kUndeclaredDependency,
    kCancelled,
    kNotAdmitted,
};

[[nodiscard]] constexpr Error MakeAssetError(AssetError code) noexcept
{
    return {kAssetErrorDomain, static_cast<std::uint32_t>(code)};
}
} // namespace pg::asset
