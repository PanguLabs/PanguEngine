#include <IOSWindow.h>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace pg::window::ios
{
namespace
{
[[nodiscard]] std::uint32_t Pixels(double points, double scale) noexcept
{
    if (!std::isfinite(points) || points <= 0.0)
    {
        return 0;
    }
    const double rounded = std::round(points * scale);
    if (rounded > static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
    {
        return 0;
    }
    return static_cast<std::uint32_t>(rounded);
}
} // namespace

Metrics Measure(double width, double height, double scale) noexcept
{
    Metrics metrics{.Width = width, .Height = height, .Scale = scale};
    if (std::isfinite(scale) && scale > 0.0)
    {
        metrics.PixelWidth = Pixels(width, scale);
        metrics.PixelHeight = Pixels(height, scale);
    }
    return metrics;
}

std::optional<Contact> TouchStream::Accept(const void* token, Phase phase, float x, float y)
{
    if (token == nullptr)
    {
        return std::nullopt;
    }
    const auto active = Active.find(token);
    if (phase == Phase::kStart)
    {
        if (active != Active.end() || LastId == std::numeric_limits<std::uint64_t>::max())
        {
            return std::nullopt;
        }
        Active.emplace(token, ++LastId);
        return Contact{.Id = LastId, .Kind = phase, .X = x, .Y = y};
    }
    if (active == Active.end())
    {
        return std::nullopt;
    }
    const Contact contact{.Id = active->second, .Kind = phase, .X = x, .Y = y};
    if (phase == Phase::kEnd || phase == Phase::kCancel)
    {
        Active.erase(active);
    }
    return contact;
}

void TouchStream::Reset() noexcept { Active.clear(); }
} // namespace pg::window::ios
