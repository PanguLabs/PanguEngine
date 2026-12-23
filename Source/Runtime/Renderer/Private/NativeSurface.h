#pragma once

#include <Result.h>
#include <variant>

// 平台 SDK 的不透明类型仅用于借用，不将平台头传入跨平台状态机。
struct HWND__; // NOLINT(bugprone-reserved-identifier, readability-identifier-naming)
struct wl_display;
struct wl_surface;
struct ANativeWindow;

namespace pg::renderer
{
struct PixelSize;
struct Win32Surface
{
    HWND__* Window{};
};

struct WaylandSurface
{
    wl_display* Display{};
    wl_surface* Surface{};
    // 宿主借出回调，将比例更新与这次 WSI 提交放进同一次表面 commit。
    const void* Context{};
    Status (*Present)(const void* context, PixelSize size, void* data, bool (*submit)(void*)) noexcept {};
    bool (*FramePending)(const void* context) noexcept {};

    [[nodiscard]] bool WaitingForFrame() const noexcept { return FramePending != nullptr && FramePending(Context); }
};

struct AndroidSurface
{
    ANativeWindow* Window{};
};

struct MetalSurface
{
    // 跨 C++ / Objective-C++ 边界借用 View 与 CAMetalLayer，由平台适配器保活。
    void* View{};
    void* Layer{};
};

using NativeSurfaceHandle = std::variant<Win32Surface, WaylandSurface, AndroidSurface, MetalSurface>;

// 仅 Engine 平台适配器构造；复制描述不会延长原生窗口或 View 的寿命。
class NativeSurface final
{
public:
    explicit NativeSurface(NativeSurfaceHandle handle) noexcept
        : HandleValue(handle)
    {
    }

    [[nodiscard]] const NativeSurfaceHandle& Handle() const noexcept { return HandleValue; }
    [[nodiscard]] bool WaitingForFrame() const noexcept
    {
        const auto* wayland = std::get_if<WaylandSurface>(&HandleValue);
        return wayland != nullptr && wayland->WaitingForFrame();
    }

private:
    NativeSurfaceHandle HandleValue;
};
} // namespace pg::renderer
