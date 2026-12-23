#include "DesktopDrawable.h"
#include "DesktopSurface.h"
#include "NativeSurface.h"
#include "NativeView.h"
#include <RendererTypes.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <expected>

namespace pg::app::detail
{
Result<Drawable> BorrowDrawable(const window::Window& window) noexcept
{
    const auto native = window::detail::BorrowNative(window);
    if (native.GetDisplay() == nullptr || native.GetSurface() == nullptr)
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kAttach, renderer::RendererError::kInvalidSurface));
    }
    const auto pixels = window.Current().Framebuffer;
    return Drawable{
        .Surface = renderer::NativeSurface{renderer::WaylandSurface{
            .Display = native.GetDisplay(),
            .Surface = native.GetSurface(),
            .Context = &window,
            .Present =
                [](const void* context, renderer::PixelSize size, void* data, bool (*submit)(void*)) noexcept
            {
                const auto& window = *static_cast<const window::Window*>(context);
                return window::detail::BorrowNative(window).Present({.Width = size.Width, .Height = size.Height}, data,
                                                                    submit);
            },
            .FramePending = [](const void* context) noexcept
            { return window::detail::BorrowNative(*static_cast<const window::Window*>(context)).WaitingForFrame(); },
        }},
        .Size = {.Width = pixels.Width, .Height = pixels.Height},
        .OutsideOutputs = native.OutsideOutputs(),
    };
}
} // namespace pg::app::detail
