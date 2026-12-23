#pragma once

#include <WindowTypes.h>
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>

namespace pg::window::detail
{
inline constexpr std::uint32_t kFractionalScaleDenominator = 120;
inline constexpr auto kMaxExtent = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());

// libdecor 用有符号整数把插件边框加到客户区，公共接口不给出四边的总厚度。
// 限制逻辑客户区到 15 位，给插件几何留出余量。物理缓冲区独立使用 32 位范围。
inline constexpr auto kMaxContentExtent = static_cast<std::uint32_t>(std::numeric_limits<std::int16_t>::max());

[[nodiscard]] constexpr bool IsValidContentExtent(Extent content) noexcept
{
    return content.Width != 0 && content.Width <= kMaxContentExtent && content.Height != 0 &&
           content.Height <= kMaxContentExtent;
}

[[nodiscard]] constexpr std::optional<Extent> ContentSuggestion(bool hasSize, int width, int height) noexcept
{
    // libdecor 0.2.2 在任一轴为零时不给出尺寸，调用方无法取得另一轴的建议值。
    if (!hasSize || width <= 0 || height <= 0)
    {
        return std::nullopt;
    }
    return Extent{.Width = static_cast<std::uint32_t>(width), .Height = static_cast<std::uint32_t>(height)};
}

struct SurfaceScale
{
    std::int32_t Buffer{1};
    std::uint32_t Fractional{};

    [[nodiscard]] constexpr std::uint64_t Numerator() const noexcept
    {
        return Fractional == 0 ? static_cast<std::uint64_t>(Buffer) * kFractionalScaleDenominator : Fractional;
    }
};

struct ModeRequest
{
    std::uint64_t Token{};
    Mode Target{};
    std::chrono::steady_clock::time_point Deadline;
    bool ObservedTarget{};
};
} // namespace pg::window::detail
