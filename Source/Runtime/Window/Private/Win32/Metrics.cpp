#include "Result.h"
#include "Window.h"
#include "WindowState.h"
#include "WindowTypes.h"
#include <cmath>
#include <cstdint>
#include <errhandlingapi.h>
#include <minwindef.h>
#include <windef.h>
#include <winuser.h>

namespace pg::window::detail
{
Metrics MeasureClient(Extent pixels, std::uint32_t dpi) noexcept
{
    const double scale = dpi == 0 ? 1.0 : static_cast<double>(dpi) / USER_DEFAULT_SCREEN_DPI;
    const auto logical = [scale](std::uint32_t size) { return static_cast<std::uint32_t>(std::round(size / scale)); };
    return {
        .Content = {.Width = logical(pixels.Width), .Height = logical(pixels.Height)},
        .Framebuffer = pixels,
        .Scale = static_cast<float>(scale),
    };
}

Point ClientPoint(Point pixels, float scale) noexcept { return {.X = pixels.X / scale, .Y = pixels.Y / scale}; }

Status WindowState::Refresh()
{
    RECT client{};
    if (GetClientRect(Handle, &client) == FALSE)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    const auto dpi = GetDpiForWindow(Handle);
    if (dpi == 0)
    {
        return Fail(Failure::kDpiContext);
    }
    const auto metrics = MeasureClient(
        {
            .Width = static_cast<std::uint32_t>(client.right - client.left),
            .Height = static_cast<std::uint32_t>(client.bottom - client.top),
        },
        dpi);
    Actual.Content = metrics.Content;
    Actual.Framebuffer = metrics.Framebuffer;
    Actual.Scale = metrics.Scale;
    return {};
}
} // namespace pg::window::detail
