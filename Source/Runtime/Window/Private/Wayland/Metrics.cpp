#include "Configuration.h"
#include "WindowState.h"

#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <cstdint>
#include <libdecor.h>
#include <optional>
#include <utility>
#include <viewporter-client-protocol.h>
#include <wayland-client-protocol.h>

namespace pg::window::detail
{
namespace
{
[[nodiscard]] bool HasState(libdecor_window_state states, libdecor_window_state flag) noexcept
{
    return (static_cast<unsigned>(states) & static_cast<unsigned>(flag)) != 0;
}

[[nodiscard]] bool IsFloating(libdecor_window_state states) noexcept
{
    constexpr auto kManaged = static_cast<unsigned>(LIBDECOR_WINDOW_STATE_MAXIMIZED) |
                              static_cast<unsigned>(LIBDECOR_WINDOW_STATE_FULLSCREEN) |
                              static_cast<unsigned>(LIBDECOR_WINDOW_STATE_TILED_LEFT) |
                              static_cast<unsigned>(LIBDECOR_WINDOW_STATE_TILED_RIGHT) |
                              static_cast<unsigned>(LIBDECOR_WINDOW_STATE_TILED_TOP) |
                              static_cast<unsigned>(LIBDECOR_WINDOW_STATE_TILED_BOTTOM);
    return (static_cast<unsigned>(states) & kManaged) == 0;
}

[[nodiscard]] std::optional<Extent> ScaleContent(Extent content, SurfaceScale scale) noexcept
{
    // 整数倍可先直接计算，确保乘积在 64 位范围内。分数倍按协议向最近整数取整。
    const auto pixels = [scale](std::uint32_t logical)
    {
        if (scale.Fractional == 0)
        {
            return static_cast<std::uint64_t>(logical) * static_cast<std::uint32_t>(scale.Buffer);
        }
        const auto numerator = static_cast<std::uint64_t>(logical) * scale.Fractional;
        constexpr auto kHalfScale = kFractionalScaleDenominator / 2;
        return (numerator + kHalfScale) / kFractionalScaleDenominator;
    };
    const auto width = pixels(content.Width);
    const auto height = pixels(content.Height);
    if (width > kMaxExtent || height > kMaxExtent || (content != Extent{} && (width == 0 || height == 0)))
    {
        return std::nullopt;
    }
    return Extent{.Width = static_cast<std::uint32_t>(width), .Height = static_cast<std::uint32_t>(height)};
}
} // namespace

Extent WindowState::ConfigurationContent(std::optional<Extent> suggested,
                                         std::optional<libdecor_window_state> flags) const noexcept
{
    const auto& actual = Events.Actual;
    const bool returning = flags && !FloatingConfiguration && IsFloating(*flags);
    return suggested.value_or(actual.Content == Extent{} || returning ? WindowedContent : actual.Content);
}

void WindowState::PublishConfiguration(Extent content, std::optional<libdecor_window_state> flags)
{
    auto& actual = Events.Actual;
    const auto previous = actual;
    if (flags)
    {
        actual.Minimized = HasState(*flags, LIBDECOR_WINDOW_STATE_SUSPENDED);
        actual.Display = HasState(*flags, LIBDECOR_WINDOW_STATE_FULLSCREEN) ? Mode::kBorderless : Mode::kWindowed;
        FloatingConfiguration = IsFloating(*flags);
    }
    actual.Content = content;
    if (FloatingConfiguration)
    {
        WindowedContent = content;
    }
    UpdateFramebuffer();

    if (actual.Minimized != previous.Minimized)
    {
        UpdateTextInput();
        Events.Notify(actual.Minimized ? EventKind::kMinimized : EventKind::kRestored);
        if (actual.Minimized)
        {
            RevokePointer(false);
        }
    }
    if (actual.Scale != previous.Scale)
    {
        Events.Notify(EventKind::kDpiChanged);
        Events.Record(UpdateCursor());
    }
    if (actual.Content != previous.Content || actual.Framebuffer != previous.Framebuffer ||
        actual.Display != previous.Display)
    {
        Events.Notify(EventKind::kResized);
    }

    if (flags)
    {
        ObserveConfiguredMode();
    }
}

void WindowState::UpdateFramebuffer()
{
    auto& actual = Events.Actual;
    SurfaceScale scale;
    if (FractionalScale)
    {
        scale.Fractional = *FractionalScale;
    }
    else if (!Native.Surface ||
             wl_surface_get_version(Native.Surface.get()) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION)
    {
        for (const auto& [name, output] : Outputs)
        {
            if (output.Entered)
            {
                scale.Buffer = std::max(scale.Buffer, output.Scale);
            }
        }
    }
    auto pixels = ScaleContent(actual.Content, scale);
    if (!pixels)
    {
        Events.Record(Fail(Failure::kScaleOverflow));
        scale = PublishedScale;
        pixels = ScaleContent(actual.Content, scale);
        if (!pixels)
        {
            scale = {};
            pixels = actual.Content;
        }
    }
    PublishedScale = scale;
    actual.Scale = static_cast<float>(scale.Numerator()) / static_cast<float>(kFractionalScaleDenominator);
    actual.Framebuffer = actual.Minimized ? Extent{} : *pixels;
}

void WindowState::SetOutputEntered(WindowOutput& output, bool entered)
{
    if (output.Entered == entered)
    {
        return;
    }
    output.Entered = entered;
    // 尚未收到首次 enter 不代表不可见。离开最后一个输出也不能伪造 suspended。
    OutsideOutputs = !entered && std::ranges::none_of(Outputs, [](const auto& item) { return item.second.Entered; });
    UpdateScale();
}

void WindowState::UpdateScale()
{
    if (Events.Actual.Content == Extent{})
    {
        return;
    }
    const auto previous = Events.Actual;
    UpdateFramebuffer();
    if (Events.Actual.Scale != previous.Scale)
    {
        Events.Notify(EventKind::kDpiChanged);
        Events.Record(UpdateCursor());
    }
    if (Events.Actual.Framebuffer != previous.Framebuffer)
    {
        Events.Notify(EventKind::kResized);
    }
}

void WindowState::SetSurfaceScale(std::int32_t bufferScale, Extent destination) const noexcept
{
    if (bufferScale != AppliedBufferScale)
    {
        wl_surface_set_buffer_scale(Native.Surface.get(), bufferScale);
    }
    if (Native.Viewport && destination != AppliedDestination)
    {
        if (destination == Extent{})
        {
            wp_viewport_set_destination(Native.Viewport.get(), -1, -1);
        }
        else
        {
            wp_viewport_set_destination(Native.Viewport.get(), static_cast<std::int32_t>(destination.Width),
                                        static_cast<std::int32_t>(destination.Height));
        }
    }
}

Status WindowState::Present(Extent pixels, void* data, bool (*submit)(void*))
{
    if (auto result = CheckIdle(); !result)
    {
        return result;
    }
    if (!Native.Surface)
    {
        return Fail(Failure::kClosed);
    }
    if (pixels == Extent{} || pixels != Events.Actual.Framebuffer || submit == nullptr)
    {
        return Fail(Failure::kInvalidArgument);
    }
    if (Native.FrameCallback)
    {
        return Fail(Failure::kBusy);
    }
    // 让本次 WSI commit 同时提交帧请求。只由主线程默认队列解除等待，
    // 避免下一次 FIFO 呈现在驱动私有队列中等帧，阻塞窗口配置与关闭消息。
    static constexpr wl_callback_listener kFrameListener{
        .done =
            [](void* context, wl_callback* callback, std::uint32_t)
        {
            auto& pending = static_cast<WindowState*>(context)->Native.FrameCallback;
            if (pending.get() == callback)
            {
                pending.reset();
            }
        },
    };
    Native.FrameCallback.reset(wl_surface_frame(Native.Surface.get()));
    if (!Native.FrameCallback || wl_callback_add_listener(Native.FrameCallback.get(), &kFrameListener, this) < 0)
    {
        Native.FrameCallback.reset();
        return Fail(Failure::kDispatch);
    }
    const DecorationDispatch dispatch(*this);
    const auto scale = PublishedScale.Buffer;
    const auto destination = PublishedScale.Fractional == 0 ? Extent{} : Events.Actual.Content;
    SetSurfaceScale(scale, destination);
    const auto previousScale = std::exchange(AppliedBufferScale, scale);
    const auto previousDestination = std::exchange(AppliedDestination, destination);
    if (!submit(data))
    {
        Native.FrameCallback.reset();
        // 提交失败时撤回尚未生效的状态，后续装饰 commit 仍使用上一次内容 buffer 的比例。
        SetSurfaceScale(previousScale, previousDestination);
        AppliedBufferScale = previousScale;
        AppliedDestination = previousDestination;
        return Fail(Failure::kDispatch);
    }
    return {};
}
} // namespace pg::window::detail
