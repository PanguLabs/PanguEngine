#include "DesktopEvents.h"
#include "InputEvent.h"
#include "NativeView.h"
#include "Result.h"
#include "Win32Input.h"
#include "Window.h"
#include <basetsd.h>
#include <bit>
#include <cstddef>
#include <errhandlingapi.h>
#include <limits>
#include <minwindef.h>
#include <windowsx.h>
#include <winuser.h>

namespace pg::app::detail
{
namespace
{
// Windows 在提升为兼容鼠标消息时保留笔/触摸签名。
[[nodiscard]] bool FromPenOrTouch(ULONG_PTR extra) { return (extra & 0xffffff00U) == 0xff515700U; }
} // namespace

void AppendRawMouse(const RAWMOUSE& mouse, const window::Metrics& metrics, DesktopEvents& events)
{
    if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 && !FromPenOrTouch(mouse.ulExtraInformation) &&
        (mouse.lLastX != 0 || mouse.lLastY != 0))
    {
        AppendInput(kMouseDevice, metrics,
                    input::MouseMotionEvent{
                        .Delta = {.X = static_cast<float>(mouse.lLastX), .Y = static_cast<float>(mouse.lLastY)},
                    },
                    events);
    }
}

Status TranslatePointer(const NativeMessage& message, const window::Metrics& metrics, DesktopEvents& events)
{
    if (message.Id == WM_CREATE)
    {
        const RAWINPUTDEVICE mouse{.usUsagePage = 1, .usUsage = 2, .dwFlags = 0, .hwndTarget = message.Handle};
        if (RegisterRawInputDevices(&mouse, 1, sizeof(mouse)) == 0)
        {
            return InputError(GetLastError());
        }
        return {};
    }
    if (message.Id == WM_INPUT)
    {
        RAWINPUT raw{};
        UINT size = sizeof(raw);
        const auto bytes =
            GetRawInputData(std::bit_cast<HRAWINPUT>(message.LParam), RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER));
        if (bytes == std::numeric_limits<UINT>::max())
        {
            return InputError(GetLastError());
        }
        if (raw.header.dwType == RIM_TYPEMOUSE && bytes >= offsetof(RAWINPUT, data) + sizeof(RAWMOUSE))
        {
            // Win32 的 RAWINPUT 标签和负载长度已在上方校验。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            AppendRawMouse(raw.data.mouse, metrics, events);
        }
        return {};
    }
    if (FromPenOrTouch(static_cast<ULONG_PTR>(message.ExtraInfo)))
    {
        return {};
    }
    using enum input::MouseButton;
    const auto button = [&](input::MouseButton value, bool down)
    { AppendInput(kMouseDevice, metrics, input::MouseButtonEvent{.Button = value, .Down = down}, events); };
    switch (message.Id)
    {
    case WM_MOUSEMOVE:
    {
        const auto point = window::detail::ClientPoint(
            {
                .X = static_cast<float>(GET_X_LPARAM(message.LParam)),
                .Y = static_cast<float>(GET_Y_LPARAM(message.LParam)),
            },
            metrics.Scale);
        AppendInput(kMouseDevice, metrics, input::MousePositionEvent{.Position = {.X = point.X, .Y = point.Y}}, events);
        break;
    }
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    {
        const float value = static_cast<float>(GET_WHEEL_DELTA_WPARAM(message.WParam)) / WHEEL_DELTA;
        AppendInput(kMouseDevice, metrics,
                    input::MouseWheelEvent{
                        .Delta =
                            {
                                .X = message.Id == WM_MOUSEHWHEEL ? value : 0.F,
                                .Y = message.Id == WM_MOUSEWHEEL ? value : 0.F,
                            },
                    },
                    events);
        break;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
        button(kLeft, message.Id == WM_LBUTTONDOWN);
        break;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        button(kMiddle, message.Id == WM_MBUTTONDOWN);
        break;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        button(kRight, message.Id == WM_RBUTTONDOWN);
        break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        if (const auto side = GET_XBUTTON_WPARAM(message.WParam); side == XBUTTON1 || side == XBUTTON2)
        {
            button(side == XBUTTON1 ? kBack : kForward, message.Id == WM_XBUTTONDOWN);
        }
        break;
    default:
        break;
    }
    return {};
}
} // namespace pg::app::detail
