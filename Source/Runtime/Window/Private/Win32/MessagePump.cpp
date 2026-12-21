#include "Window.h"
#include "WindowState.h"
#include <algorithm>
#include <basetsd.h>
#include <chrono>
#include <errhandlingapi.h>
#include <imm.h>
#include <minwindef.h>
#include <optional>
#include <utility>
#include <winbase.h>
#include <windef.h>
#include <winuser.h>

namespace pg::window
{
namespace detail
{
void WindowState::Notify(EventKind kind)
{
    Record(Sink->OnWindow({
        .NativeGeneration = Actual.Id,
        .Actual = Actual,
        .Kind = kind,
        .Timestamp = std::chrono::steady_clock::now(),
    }));
}

LRESULT CALLBACK WindowState::Procedure(HWND handle, UINT id, WPARAM wParam, LPARAM lParam)
{
    // Win32 在 WM_NCCREATE 提供 CreateWindowExW 的对象地址，后续消息均从该窗口取回。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
    auto* state = reinterpret_cast<WindowState*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
    if (id == WM_NCCREATE)
    {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        state = static_cast<WindowState*>(reinterpret_cast<const CREATESTRUCTW*>(lParam)->lpCreateParams);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        state->Handle = handle;
    }
    if (state == nullptr)
    {
        return DefWindowProcW(handle, id, wParam, lParam);
    }
    const bool nested = std::exchange(state->InCallback, true);
    if (state->NativeSink != nullptr)
    {
        state->Record(state->NativeSink->OnMessage({
            .Handle = handle,
            .Id = id,
            .WParam = wParam,
            .LParam = lParam,
            .ExtraInfo = GetMessageExtraInfo(),
            .Actual = state->Actual,
            .TextEnabled = state->TextEnabled,
        }));
    }
    bool handled = false;
    switch (id)
    {
    case WM_CREATE:
        state->TextEnabled = false;
        ImmAssociateContext(handle, nullptr);
        break;
    case WM_IME_COMPOSITION:
    case WM_IME_CHAR:
        // 适配器已直接读取 GCS_RESULTSTR，默认分派会再生成 WM_IME_CHAR / WM_CHAR。
        handled = state->TextEnabled && state->NativeSink != nullptr;
        break;
    case WM_IME_SETCONTEXT:
        if (state->TextEnabled && state->NativeSink != nullptr)
        {
            lParam = static_cast<LPARAM>(static_cast<UINT_PTR>(lParam) &
                                         ~static_cast<UINT_PTR>(ISC_SHOWUICOMPOSITIONWINDOW));
        }
        break;
    case WM_CLOSE:
        state->Notify(EventKind::kCloseRequested);
        handled = true;
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        state->Actual.Focused = id == WM_SETFOCUS;
        state->Notify(state->Actual.Focused ? EventKind::kFocusGained : EventKind::kFocusLost);
        if (!state->Actual.Focused)
        {
            state->RevokePointer();
        }
        break;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT)
        {
            ::SetCursor(state->CursorVisible && !state->Actual.Relative ? state->Cursor : nullptr);
            state->InCallback = nested;
            return TRUE;
        }
        break;
    case WM_MOVE:
        if (state->Actual.Relative)
        {
            state->Record(state->SetRelative(true));
        }
        break;
    case WM_SIZE:
    {
        const bool minimized = wParam == SIZE_MINIMIZED;
        const bool changed = std::exchange(state->Actual.Minimized, minimized) != minimized;
        state->Record(state->Refresh());
        if (minimized)
        {
            state->RevokePointer();
        }
        else if (state->Actual.Relative)
        {
            state->Record(state->SetRelative(true));
        }
        if (changed)
        {
            state->Notify(minimized ? EventKind::kMinimized : EventKind::kRestored);
        }
        state->Notify(EventKind::kResized);
        break;
    }
    case WM_DPICHANGED:
    {
        // 建议矩形仅在本次分派有效，先发布 DPI，再接收 SetWindowPos 同步产生的尺寸消息。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        RECT suggested = *reinterpret_cast<const RECT*>(lParam);
        state->Record(state->Refresh());
        state->Notify(EventKind::kDpiChanged);
        if ((static_cast<DWORD>(GetWindowLongPtrW(handle, GWL_STYLE)) & WS_POPUP) != 0)
        {
            MONITORINFO monitor{};
            monitor.cbSize = sizeof(monitor);
            if (GetMonitorInfoW(MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST), &monitor) != 0)
            {
                suggested = monitor.rcMonitor;
            }
            else
            {
                state->Record(Fail(Failure::kNative, GetLastError()));
            }
        }
        if (SetWindowPos(handle, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                         suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE) == FALSE)
        {
            state->Record(Fail(Failure::kNative, GetLastError()));
        }
        handled = true;
        break;
    }
    case WM_CAPTURECHANGED:
        state->Actual.Captured = false;
        if (!state->Releasing)
        {
            state->RevokePointer();
            state->Notify(EventKind::kCaptureLost);
        }
        break;
    case WM_DESTROY:
        state->RevokePointer();
        state->Notify(EventKind::kSurfaceInvalidated);
        break;
    default:
        break;
    }
    const LRESULT result = handled ? 0 : DefWindowProcW(handle, id, wParam, lParam);
    if (id == WM_NCDESTROY)
    {
        SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
        state->Handle = nullptr;
    }
    state->InCallback = nested;
    return result;
}
} // namespace detail

namespace
{
[[nodiscard]] Status DispatchQueued(detail::WindowState& state,
                                    std::optional<std::chrono::steady_clock::time_point> deadline)
{
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE)
    {
        if (message.message == WM_QUIT)
        {
            const bool nested = std::exchange(state.InCallback, true);
            state.Notify(EventKind::kCloseRequested);
            state.InCallback = nested;
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
        if (deadline && std::chrono::steady_clock::now() >= *deadline)
        {
            break;
        }
    }
    return state.TakeResult();
}
} // namespace

Status Window::Pump()
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return ready;
    }
    return DispatchQueued(*State, std::nullopt);
}

Status Window::Wait(std::chrono::milliseconds maximum)
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return ready;
    }
    using namespace std::chrono_literals;
    const auto budget = std::clamp(maximum, 0ms, 16ms);
    const auto deadline = std::chrono::steady_clock::now() + budget;
    const auto wake =
        MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(budget.count()), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (wake == WAIT_FAILED)
    {
        State->Record(detail::Fail(detail::Failure::kNative, GetLastError()));
    }
    if (wake != WAIT_OBJECT_0 || (budget > 0ms && std::chrono::steady_clock::now() >= deadline))
    {
        return State->TakeResult();
    }
    // 零时限轮询至多一条；正常等待只使用睡眠后剩余的预算，在消息边界交还线程。
    return DispatchQueued(*State, deadline);
}
} // namespace pg::window
