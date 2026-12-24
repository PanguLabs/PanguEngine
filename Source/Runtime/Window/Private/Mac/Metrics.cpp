#include "NativeView.h"

#include <WindowTypes.h>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace pg::window::detail
{
std::optional<Extent> BackingSize(double width, double height) noexcept
{
    if (!std::isfinite(width) || !std::isfinite(height) || width < 0.0 || height < 0.0)
    {
        return std::nullopt;
    }
    const auto roundedWidth = std::round(width);
    const auto roundedHeight = std::round(height);
    constexpr auto kMaximum = static_cast<double>(std::numeric_limits<std::uint32_t>::max());
    if (roundedWidth > kMaximum || roundedHeight > kMaximum)
    {
        return std::nullopt;
    }
    if (roundedWidth == 0.0 || roundedHeight == 0.0)
    {
        return Extent{};
    }
    return Extent{
        .Width = static_cast<std::uint32_t>(roundedWidth),
        .Height = static_cast<std::uint32_t>(roundedHeight),
    };
}
} // namespace pg::window::detail
