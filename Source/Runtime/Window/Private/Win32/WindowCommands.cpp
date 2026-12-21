#include "Result.h"
#include "Window.h"
#include "WindowState.h"
#include "WindowTypes.h"
#include <basetsd.h>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <errhandlingapi.h>
#include <expected>
#include <minwindef.h>
#include <string>
#include <thread>
#include <variant>
#include <vector>
#include <windef.h>
#include <winerror.h>
#include <winuser.h>

namespace pg::window
{
namespace detail
{
namespace
{
Status SetStyle(HWND window, DWORD style)
{
    SetLastError(ERROR_SUCCESS);
    if (SetWindowLongPtrW(window, GWL_STYLE, static_cast<LONG_PTR>(style)) == 0 && GetLastError() != ERROR_SUCCESS)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return {};
}

Status Restore(HWND handle, const SavedWindow& saved)
{
    if (auto style = SetStyle(handle, saved.Style); !style)
    {
        return style;
    }
    const UINT visibility = (saved.Style & WS_VISIBLE) != 0 ? SWP_SHOWWINDOW : 0U;
    if ((SetWindowPlacement(handle, &saved.Placement) == 0) ||
        (SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                      SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | visibility) == 0))
    {
        return Fail(Failure::kNative, GetLastError());
    }
    if ((IsZoomed(handle) != 0) || (IsIconic(handle) != 0))
    {
        return {};
    }
    return SizeClient(handle, saved.Content, saved.Style, Mode::kWindowed);
}

Status Borderless(HWND handle, DWORD style)
{
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    if (auto result = SetStyle(handle, (style & ~static_cast<DWORD>(WS_OVERLAPPEDWINDOW)) | WS_POPUP); !result)
    {
        return result;
    }
    const auto& bounds = monitor.rcMonitor;
    RECT actual{};
    if ((SetWindowPos(handle, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                      SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) == 0) ||
        (GetWindowRect(handle, &actual) == 0) || (EqualRect(&bounds, &actual) == 0))
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return {};
}
Status SetTitle(HWND handle, const std::string& title)
{
    const auto wide = ToWide(title);
    if (!wide)
    {
        return std::unexpected(wide.error());
    }
    if (SetWindowTextW(handle, wide->c_str()) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    SetLastError(ERROR_SUCCESS);
    const int length = GetWindowTextLengthW(handle);
    if ((length == 0 && GetLastError() != ERROR_SUCCESS) || length == INT_MAX)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    std::vector<wchar_t> buffer(static_cast<std::size_t>(length) + 1);
    SetLastError(ERROR_SUCCESS);
    const int count = GetWindowTextW(handle, buffer.data(), length + 1);
    if ((count == 0 && GetLastError() != ERROR_SUCCESS) ||
        *wide != std::wstring_view(buffer.data(), static_cast<std::size_t>(count)))
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return {};
}
} // namespace
Status WindowState::SwitchMode(Mode mode)
{
    if (mode != Mode::kBorderless && mode != Mode::kWindowed)
    {
        return Fail(Failure::kInvalidArgument);
    }
    const auto style = static_cast<DWORD>(GetWindowLongPtrW(Handle, GWL_STYLE));
    auto const readMode = [&]
    {
        return (static_cast<DWORD>(GetWindowLongPtrW(Handle, GWL_STYLE)) & WS_POPUP) != 0 ? Mode::kBorderless
                                                                                          : Mode::kWindowed;
    };
    Actual.Display = readMode();
    if (mode == Actual.Display)
    {
        return {};
    }
    if (auto refreshed = Refresh(); !refreshed)
    {
        return refreshed;
    }
    SavedWindow previous{.Style = style, .Content = Actual.Content};
    previous.Placement.length = sizeof(WINDOWPLACEMENT);
    if (GetWindowPlacement(Handle, &previous.Placement) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    const bool entering = mode == Mode::kBorderless;
    if (!entering && !Windowed)
    {
        return Fail(Failure::kInvalidArgument);
    }
    if (entering)
    {
        Windowed = previous;
    }
    auto result = entering ? Borderless(Handle, style) : Restore(Handle, *Windowed);
    if (result && readMode() != mode)
    {
        result = Fail(Failure::kNative);
    }
    if (!result)
    {
        Record(entering ? Restore(Handle, previous) : Borderless(Handle, previous.Style));
    }
    Actual.Display = readMode();
    if (Actual.Display == Mode::kWindowed)
    {
        Windowed.reset();
    }
    return result;
}
} // namespace detail

Capabilities Window::Supported() const noexcept
{
    if (State->Owner != std::this_thread::get_id() || State->Handle == nullptr)
    {
        return {};
    }
    return {
        .Title = true,
        .Size = State->Resizable,
        .Display = true,
        .Capture = true,
        .Relative = true,
        .Cursor = true,
        .Clipboard = true,
    };
}

Status Window::Apply(std::uint64_t token, const Control& control)
{
    if (auto ready = State->CheckOpen(); !ready)
    {
        return ready;
    }
    Status result;
    Outcome outcome = Outcome::kSucceeded;
    if (const auto* title = std::get_if<std::string>(&control))
    {
        result = detail::SetTitle(State->Handle, *title);
    }
    else if (const auto* content = std::get_if<Extent>(&control))
    {
        if (!Supported().Size)
        {
            outcome = Outcome::kUnsupported;
        }
        else if (State->Actual.Display != Mode::kWindowed)
        {
            result = detail::Fail(detail::Failure::kInvalidArgument);
        }
        else
        {
            result =
                detail::SizeClient(State->Handle, *content,
                                   static_cast<DWORD>(GetWindowLongPtrW(State->Handle, GWL_STYLE)), Mode::kWindowed);
        }
    }
    else if (const auto* mode = std::get_if<Mode>(&control))
    {
        result = State->SwitchMode(*mode);
    }
    else if (const auto* capture = std::get_if<Capture>(&control))
    {
        result = State->SetCaptureEnabled(capture->Enabled);
    }
    else
    {
        result = State->SetRelative(std::get<RelativeMouse>(control).Enabled);
    }
    auto refreshed = State->Refresh();
    // 同步 WM_SIZE、WM_CAPTURECHANGED 等生命周期事件只有状态；仅命令返回处签发 token。
    if (!result || !refreshed || !State->DispatchResult)
    {
        outcome = Outcome::kFailed;
    }
    State->Actual = Current();
    if (token == 0)
    {
        if (!result)
        {
            return result;
        }
        if (!refreshed)
        {
            return refreshed;
        }
        return State->TakeResult();
    }
    State->InCallback = true;
    State->Record(State->Sink->OnWindow({
        .NativeGeneration = State->Actual.Id,
        .Actual = State->Actual,
        .Kind = EventKind::kConfirmation,
        .Timestamp = std::chrono::steady_clock::now(),
        .Ack = Confirmation{.Token = token, .Actual = State->Actual, .Outcome = outcome},
    }));
    State->InCallback = false;
    return State->TakeResult();
}
} // namespace pg::window
