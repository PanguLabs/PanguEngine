#include "Result.h"
#include "Window.h"
#include "WindowState.h"
#include "WindowTypes.h"
#include <errhandlingapi.h>
#include <expected>
#include <minwindef.h>
#include <optional>
#include <windef.h>
#include <winuser.h>

#include <utility>
#include <winnt.h>

namespace pg::window
{
namespace detail
{
namespace
{
Result<RECT> ClientBounds(HWND window)
{
    RECT client{};
    if (GetClientRect(window, &client) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    POINT origin{};
    if ((ClientToScreen(window, &origin) == 0) || (OffsetRect(&client, origin.x, origin.y) == 0) ||
        (IsRectEmpty(&client) != 0))
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return client;
}
} // namespace
Status AcquireFocusedCapture(HWND handle)
{
    if (handle == nullptr || GetFocus() != handle)
    {
        return Fail(Failure::kNative);
    }
    SetCapture(handle);
    if (GetCapture() != handle)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return {};
}
Status WindowState::SetCaptureEnabled(bool enabled)
{
    if (enabled)
    {
        if (GetForegroundWindow() != Handle || Actual.Minimized)
        {
            return Fail(Failure::kNative);
        }
        if (auto result = AcquireFocusedCapture(Handle); !result)
        {
            return result;
        }
    }
    else if (GetCapture() == Handle)
    {
        Releasing = true;
        const bool released = ReleaseCapture() != FALSE;
        Releasing = false;
        if (!released)
        {
            return Fail(Failure::kNative, GetLastError());
        }
    }
    Actual.Captured = GetCapture() == Handle;
    if (Actual.Captured != enabled)
    {
        return Fail(Failure::kNative);
    }
    return {};
}
Status WindowState::RefreshCursor() const
{
    POINT cursor{};
    if (GetCapture() == Handle ||
        ((GetCursorPos(&cursor) != 0) && WindowFromPoint(cursor) == Handle && (ScreenToClient(Handle, &cursor) != 0) &&
         cursor.x >= 0 && cursor.y >= 0 && std::cmp_less(cursor.x, Actual.Framebuffer.Width) &&
         std::cmp_less(cursor.y, Actual.Framebuffer.Height)))
    {
        auto* const requested = CursorVisible && !Actual.Relative ? Cursor : nullptr;
        ::SetCursor(requested);
        if (GetCursor() != requested)
        {
            return Fail(Failure::kNative);
        }
    }
    return {};
}
Status WindowState::SetRelative(bool enabled)
{
    if (enabled)
    {
        if (GetFocus() != Handle || GetForegroundWindow() != Handle || Actual.Minimized)
        {
            return Fail(Failure::kNative);
        }
        const auto bounds = ClientBounds(Handle);
        if (!bounds)
        {
            return std::unexpected(bounds.error());
        }
        if (auto result = SetOwnedClip(OwnedClip, &*bounds, {}); !result)
        {
            return result;
        }
    }
    else if (auto result = SetOwnedClip(OwnedClip, nullptr, {}); !result)
    {
        return result;
    }
    Actual.Relative = enabled;
    if (!enabled)
    {
        CursorVisible = true;
    }
    return RefreshCursor();
}
Status SetOwnedClip(std::optional<RECT>& owned, const RECT* bounds, const ClipApi& api)
{
    if (bounds != nullptr)
    {
        if (api.Set(bounds) == 0)
        {
            return Fail(Failure::kNative, GetLastError());
        }
        owned = *bounds;
    }
    if (!owned)
    {
        return {};
    }
    // 全局裁剪可能已被外部替换。回读失败保留记录，供后续撤销时重新核实。
    RECT current{};
    if (api.Get(&current) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    if (EqualRect(&current, &*owned) == 0)
    {
        owned.reset();
        if (bounds != nullptr)
        {
            return Fail(Failure::kNative);
        }
        return {};
    }
    if (bounds == nullptr)
    {
        if (api.Set(nullptr) == 0)
        {
            return Fail(Failure::kNative, GetLastError());
        }
        owned.reset();
    }
    return {};
}
void WindowState::RevokePointer()
{
    CursorVisible = true;
    Record(SetRelative(false));
    Record(SetCaptureEnabled(false));
    Record(RefreshCursor());
}
} // namespace detail
Status Window::SetCursor(CursorShape shape, bool visible)
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return ready;
    }
    LPCTSTR resource{};
    switch (shape)
    {
    case CursorShape::kArrow:
        resource = IDC_ARROW;
        break;
    case CursorShape::kText:
        resource = IDC_IBEAM;
        break;
    case CursorShape::kHand:
        resource = IDC_HAND;
        break;
    case CursorShape::kResizeHorizontal:
        resource = IDC_SIZEWE;
        break;
    case CursorShape::kResizeVertical:
        resource = IDC_SIZENS;
        break;
    case CursorShape::kResizeNwSe:
        resource = IDC_SIZENWSE;
        break;
    case CursorShape::kResizeNeSw:
        resource = IDC_SIZENESW;
        break;
    case CursorShape::kForbidden:
        resource = IDC_NO;
        break;
    default:
        return detail::Fail(detail::Failure::kInvalidArgument);
    }
    auto* const cursor = LoadCursor(nullptr, resource);
    if (cursor == nullptr)
    {
        return detail::Fail(detail::Failure::kNative, GetLastError());
    }
    State->Cursor = cursor;
    State->CursorVisible = visible;
    return State->RefreshCursor();
}
} // namespace pg::window
