#include "Window.h"
#include "NativeView.h"
#include "Result.h"
#include "WindowState.h"
#include "WindowTypes.h"
#include <climits>
#include <cstddef>
#include <cstdint>
#include <errhandlingapi.h>
#include <exception>
#include <expected>
#include <libloaderapi.h>
#include <memory>
#include <minwindef.h>
#include <string>
#include <string_view>
#include <stringapiset.h>
#include <thread>
#include <utility>
#include <winbase.h>
#include <windef.h>
#include <winerror.h>
#include <winnls.h>
#include <winnt.h>
#include <winuser.h>

namespace pg::window
{
namespace
{
using detail::Fail;
using detail::Failure;

struct ThreadPump
{
    std::uint64_t Generation{};
    bool InUse{};
};

ThreadPump& CurrentPump() noexcept
{
    static thread_local ThreadPump pump;
    return pump;
}

} // namespace
Result<std::wstring> detail::ToWide(std::string_view text)
{
    if (text.empty())
    {
        return std::wstring{};
    }
    if (text.size() > INT_MAX || text.contains('\0'))
    {
        return Fail(Failure::kInvalidArgument);
    }
    const int count =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (count == 0)
    {
        return Fail(Failure::kInvalidArgument, GetLastError());
    }
    std::wstring wide(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(),
                            count) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return wide;
}

namespace
{
[[nodiscard]] Status EnableDpi()
{
    if (SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) == FALSE)
    {
        const DWORD code = GetLastError();
        if (code != ERROR_ACCESS_DENIED)
        {
            return Fail(Failure::kDpiContext, code);
        }
    }
    if (AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) ==
        FALSE)
    {
        return Fail(Failure::kDpiContext);
    }
    return {};
}

} // namespace
Status detail::SizeClient(HWND handle, Extent content, DWORD style, Mode display)
{
    if (display == Mode::kBorderless)
    {
        MONITORINFO info{};
        info.cbSize = sizeof(MONITORINFO);
        if (GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &info) == FALSE ||
            SetWindowPos(handle, nullptr, info.rcMonitor.left, info.rcMonitor.top,
                         info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
                         SWP_NOZORDER | SWP_NOACTIVATE) == FALSE)
        {
            return Fail(Failure::kNative, GetLastError());
        }
        return {};
    }
    const UINT dpi = GetDpiForWindow(handle);
    if (dpi == 0 || content.Width == 0 || content.Height == 0 || content.Width > INT_MAX || content.Height > INT_MAX)
    {
        return Fail(Failure::kInvalidArgument);
    }
    RECT outer{
        .left = 0,
        .top = 0,
        .right = MulDiv(static_cast<int>(content.Width), static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI),
        .bottom = MulDiv(static_cast<int>(content.Height), static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI),
    };
    if (outer.right <= 0 || outer.bottom <= 0)
    {
        return Fail(Failure::kInvalidArgument);
    }
    if (AdjustWindowRectExForDpi(&outer, style, FALSE, 0, dpi) == FALSE)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    const auto width = static_cast<std::int64_t>(outer.right) - outer.left;
    const auto height = static_cast<std::int64_t>(outer.bottom) - outer.top;
    if (width <= 0 || height <= 0 || width > INT_MAX || height > INT_MAX)
    {
        return Fail(Failure::kInvalidArgument);
    }
    if (SetWindowPos(handle, nullptr, 0, 0, static_cast<int>(width), static_cast<int>(height),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) == FALSE)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    return {};
}

namespace
{
[[nodiscard]] Result<int> Dialog(detail::WindowState& state, std::string_view message, UINT flags)
{
    if (auto ready = state.CheckOpen(); !ready)
    {
        return std::unexpected(ready.error());
    }
    const auto wide = detail::ToWide(message);
    if (!wide)
    {
        return std::unexpected(wide.error());
    }
    const int choice = MessageBoxW(state.Handle, wide->c_str(), L"Pangu", flags);
    if (choice == 0)
    {
        state.Record(Fail(Failure::kNative, GetLastError()));
    }
    if (auto result = state.TakeResult(); !result)
    {
        return std::unexpected(result.error());
    }
    return choice;
}
} // namespace

Status detail::WindowState::CheckThread() const
{
    if (Owner != std::this_thread::get_id())
    {
        return Fail(Failure::kWrongThread);
    }
    if (InCallback)
    {
        return Fail(Failure::kBusy);
    }
    return {};
}

Status detail::WindowState::CheckOpen() const
{
    if (auto result = CheckThread(); !result)
    {
        return result;
    }
    if (Handle == nullptr)
    {
        return Fail(Failure::kClosed);
    }
    return {};
}

void detail::WindowState::Record(Status result)
{
    if (DispatchResult && !result)
    {
        DispatchResult = result;
    }
}

Status detail::WindowState::TakeResult() { return std::exchange(DispatchResult, {}); }

Window::Window()
    : State(std::make_unique<detail::WindowState>())
{
}

Window::~Window()
{
    if (State->ClassName != nullptr)
    {
        // 活窗口仍引用 State，不能带着悬垂的 WndProc 或注册类退出析构。
        if (!Close() && State->ClassName != nullptr)
        {
            std::terminate();
        }
    }
}

Status Window::Open(const Settings& settings, Role role, EventSink& sink)
{
    if (auto result = State->CheckThread(); !result)
    {
        return result;
    }
    auto& pump = CurrentPump();
    if (pump.InUse)
    {
        return Fail(Failure::kBusy);
    }
    if (auto result = EnableDpi(); !result)
    {
        return result;
    }
    const bool editor = role == Role::kEditor;
    const auto title =
        detail::ToWide(editor ? std::string_view{"Pangu Scene Editor"} : std::string_view{settings.Title});
    if (!title)
    {
        return std::unexpected(title.error());
    }
    const LPCWSTR name = editor ? L"PanguSceneEditor" : L"PanguApplication";
    State->Instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW descriptor{};
    descriptor.cbSize = sizeof(descriptor);
    descriptor.lpfnWndProc = detail::WindowState::Procedure;
    descriptor.hInstance = State->Instance;
    descriptor.hCursor = LoadCursor(nullptr, IDC_ARROW);
    descriptor.lpszClassName = name;
    if (RegisterClassExW(&descriptor) == 0)
    {
        return Fail(Failure::kNative, GetLastError());
    }
    State->ClassName = name;
    pump.InUse = true;
    State->Sink = &sink;
    State->NativeSink = dynamic_cast<detail::NativeEventSink*>(&sink);
    const auto display = editor ? Mode::kWindowed : settings.Display;
    State->Actual = {.Id = ++pump.Generation};
    State->Windowed.reset();
    State->Cursor = descriptor.hCursor;
    State->CursorVisible = true;
    State->Resizable = editor || settings.Resizable;
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (!State->Resizable)
    {
        style &= ~static_cast<DWORD>(WS_THICKFRAME | WS_MAXIMIZEBOX);
    }
    // 先让系统选择实际显示器，再按该窗口的 DPI 设置客户区。
    auto* const handle = CreateWindowExW(0, name, title->c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                         CW_USEDEFAULT, nullptr, nullptr, State->Instance, State.get());
    if (handle == nullptr)
    {
        State->Record(Fail(Failure::kNative, GetLastError()));
    }
    else
    {
        State->Record(detail::SizeClient(handle, editor ? Extent{.Width = 1120, .Height = 720} : settings.Content,
                                         style, Mode::kWindowed));
        if (display == Mode::kBorderless && State->DispatchResult)
        {
            State->Record(State->SwitchMode(display));
            if (State->Windowed)
            {
                // 启动无边框时先在隐藏窗口上保存几何信息；首次返回窗口化应恢复为可见。
                State->Windowed->Style |= WS_VISIBLE;
                State->Windowed->Placement.showCmd = SW_SHOWNORMAL;
            }
        }
        if (State->DispatchResult)
        {
            ShowWindow(handle, SW_SHOWNORMAL);
            State->Record(State->Refresh());
        }
    }
    auto result = State->TakeResult();
    if (!result)
    {
        // 首次分派失败直接返给调用方，清理自身的失败保留给后续 Close。
        State->Record(Close());
    }
    return result;
}

Metrics Window::Current() const noexcept
{
    if (State->Owner != std::this_thread::get_id() || State->Handle == nullptr)
    {
        return {};
    }
    auto actual = State->Actual;
    actual.Captured = GetCapture() == State->Handle;
    if (State->OwnedClip)
    {
        RECT clip{};
        actual.Relative = GetClipCursor(&clip) != FALSE && EqualRect(&clip, &*State->OwnedClip) != FALSE;
    }
    actual.Focused = GetFocus() == State->Handle && GetForegroundWindow() == State->Handle;
    return actual;
}

detail::NativeView detail::BorrowNative(const Window& window) noexcept
{
    return {.Handle = window.State->Owner == std::this_thread::get_id() ? window.State->Handle : nullptr};
}

Status Window::Close()
{
    if (auto result = State->CheckThread(); !result)
    {
        return result;
    }
    if (State->Handle != nullptr && DestroyWindow(State->Handle) == FALSE)
    {
        State->Record(Fail(Failure::kNative, GetLastError()));
        return State->TakeResult();
    }
    State->Sink = nullptr;
    State->NativeSink = nullptr;
    if (State->ClassName != nullptr && UnregisterClassW(State->ClassName, State->Instance) == FALSE)
    {
        State->Record(Fail(Failure::kNative, GetLastError()));
        return State->TakeResult();
    }
    if (State->ClassName != nullptr)
    {
        CurrentPump().InUse = false;
        State->ClassName = nullptr;
    }
    return State->TakeResult();
}

Result<DialogChoice> Window::ConfirmUnsaved(std::string_view message)
{
    const auto result = Dialog(*State, message, MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
    if (!result)
    {
        return std::unexpected(result.error());
    }
    switch (*result)
    {
    case IDYES:
        return DialogChoice::kSave;
    case IDNO:
        return DialogChoice::kDiscard;
    default:
        return DialogChoice::kCancel;
    }
}

Status Window::ShowError(std::string_view message)
{
    const auto result = Dialog(*State, message, MB_OK | MB_ICONERROR);
    if (!result)
    {
        return std::unexpected(result.error());
    }
    return {};
}
} // namespace pg::window
