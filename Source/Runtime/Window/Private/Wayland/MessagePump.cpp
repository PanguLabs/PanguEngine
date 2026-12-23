#include "NativeView.h"
#include "WindowState.h"
#include <Result.h>
#include <Window.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <libdecor.h>
#include <optional>
#include <utility>
#include <wayland-client-core.h>

namespace pg::window::detail
{
Status WindowState::Dispatch(std::chrono::milliseconds budget)
{
    auto* display = Native.Connection.get();
    if (const int error = wl_display_get_error(display); error != 0)
    {
        FailModeChange();
        [[maybe_unused]] const auto dispatched = Events.TakeResult();
        return FailErrno(Failure::kDispatch, error);
    }
    CheckModeTimeout(std::chrono::steady_clock::now());
    if (Events.Sink != nullptr)
    {
        if (const auto pending = std::exchange(PendingSeat, std::nullopt))
        {
            UpdateSeatCapabilities(pending->Capabilities);
        }
    }
    // libdecor 负责 Wayland 默认队列及装饰插件的分派，宿主不再并行读取同一连接。
    constexpr std::chrono::milliseconds kMaxPoll{16};
    auto timeout = std::clamp(budget, std::chrono::milliseconds::zero(), kMaxPoll);
    if (Events.NativeSink != nullptr)
    {
        if (const auto deadline = Events.NativeSink->NextKeyboardRepeat())
        {
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(*deadline - KeyboardClock::now());
            timeout = std::min(timeout, std::max(remaining, std::chrono::milliseconds::zero()));
        }
    }
    errno = 0;
    const int dispatched = libdecor_dispatch(Native.Decorations.get(), static_cast<int>(timeout.count()));
    const int dispatchError = errno;
    Clipboard.Poll();
    if (const int error = wl_display_get_error(display); error != 0)
    {
        Events.Record(FailErrno(Failure::kDispatch, error));
        FailModeChange();
    }
    else if (dispatched < 0 && dispatchError != EINTR)
    {
        Events.Record(FailErrno(Failure::kDispatch, dispatchError));
        FailModeChange();
    }
    // 先处理已接收的释放和失焦，再判断本次是否需要重复。
    if (Events.NativeSink != nullptr && KeyboardEntered && !Events.Actual.Minimized && Events.DispatchResult)
    {
        if (const auto deadline = Events.NativeSink->NextKeyboardRepeat();
            deadline && *deadline <= KeyboardClock::now())
        {
            DispatchKeyboard(KeyboardTick{});
        }
    }
    CheckModeTimeout(std::chrono::steady_clock::now());
    return Events.TakeResult();
}
} // namespace pg::window::detail

namespace pg::window
{
Status Window::Pump() { return Wait(std::chrono::milliseconds::zero()); }

Status Window::Wait(std::chrono::milliseconds maximum)
{
    if (auto result = State->CheckIdle(); !result)
    {
        return result;
    }
    if (!State->Native.Connection)
    {
        return detail::Fail(detail::Failure::kClosed);
    }
    const detail::DecorationDispatch dispatch(*State);
    return State->Dispatch(maximum);
}
} // namespace pg::window
