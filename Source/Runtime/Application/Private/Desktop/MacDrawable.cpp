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
    if (native.View == nullptr || native.Layer == nullptr)
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kAttach, renderer::RendererError::kInvalidSurface));
    }
    const auto actual = window.Current();
    const auto pixels = actual.Minimized ? window::Extent{} : actual.Framebuffer;
    return Drawable{
        .Surface = renderer::NativeSurface{renderer::MetalSurface{.View = native.View, .Layer = native.Layer}},
        .Size = {.Width = pixels.Width, .Height = pixels.Height},
    };
}
} // namespace pg::app::detail
