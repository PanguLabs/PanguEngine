#pragma once

#include <SceneContentTypes.h>
#include <charconv>
#include <cstddef>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::scene::detail
{
inline constexpr std::size_t kIdHalfLength = 16;

template <typename Tag>
[[nodiscard]] bool ParseSceneId(std::string_view hex, PersistentId<Tag>& id)
{
    if (hex.size() != kIdHalfLength * 2)
    {
        return false;
    }
    const auto highHalf = hex.substr(0, kIdHalfLength);
    const auto lowHalf = hex.substr(kIdHalfLength);
    const auto* const middle = std::to_address(highHalf.end());
    const auto* const end = std::to_address(lowHalf.end());
    const auto high = std::from_chars(std::to_address(highHalf.begin()), middle, id.High, 16);
    const auto low = std::from_chars(std::to_address(lowHalf.begin()), end, id.Low, 16);
    return high.ec == std::errc{} && high.ptr == middle && low.ec == std::errc{} && low.ptr == end && id.IsValid();
}

template <typename Tag>
std::string WriteId(PersistentId<Tag> id)
{
    return std::format("{:0{}x}{:0{}x}", id.High, kIdHalfLength, id.Low, kIdHalfLength);
}

} // namespace pg::scene::detail
