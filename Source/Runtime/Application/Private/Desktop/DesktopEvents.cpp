#include "DesktopEvents.h"
#include "DesktopDevice.h"
#include <InputEvent.h>
#include <PanguPlatform.h>
#include <Result.h>
#include <Window.h>
#include <chrono>
#if PG_PLATFORM_MACOS
#include "NativeView.h"
#include <variant>
#endif
#ifdef __linux__
#include <cstddef>
#include <iterator>
#endif
#include <utility>
#include <vector>

namespace pg::app::detail
{
#if PG_PLATFORM_MACOS
Status DesktopEvents::OnMessage(const window::detail::NativeMessage& message)
{
    const auto& actual = message.Actual;
    // Open 可能在安装接收者之前已获得焦点，以新代次的首条样本初始化。
    if (actual.Id > InputGeneration)
    {
        OnTextInputReset(actual);
        InputGeneration = actual.Id;
        TextGeneration = 0;
        InputFocused = actual.Focused && !actual.Minimized;
        State.Held.reset();
        MouseButtons.reset();
        ImeKeys.reset();
    }
    if (!InputFocused || !actual.Focused || actual.Minimized || actual.Id != InputGeneration)
    {
        return {};
    }
    std::visit([&](const auto& sample) { OnSample(sample, actual); }, message.Sample);
    return {};
}
#endif

void DesktopEvents::Push(DesktopEvent event) { Pending.push_back(std::move(event)); }
std::vector<DesktopEvent> DesktopEvents::Drain()
{
#ifdef __linux__
    if (PendingScroll)
    {
        // 滚轮尚未收齐。先交付它之前的样本，保留后续样本的相对顺序。
        const auto end = Pending.begin() + static_cast<std::ptrdiff_t>(*PendingScroll);
        std::vector<DesktopEvent> ready{std::make_move_iterator(Pending.begin()), std::make_move_iterator(end)};
        Pending.erase(Pending.begin(), end);
        PendingScroll = 0;
        return ready;
    }
#endif
    return std::exchange(Pending, {});
}
Status DesktopEvents::OnWindow(const window::WindowEvent& event)
{
#ifdef __linux__
    using enum window::EventKind;
    if (event.Kind == kFocusGained)
    {
        State.Focused = State.Entered;
    }
    else if (event.Kind == kSurfaceInvalidated)
    {
        OnTextInputReset(event.Actual);
        State = {};
    }
    else if (event.Kind == kMinimized)
    {
        State.Suspended = true;
        State.CancelRepeat();
        OnTextInputReset(event.Actual);
    }
    else if (event.Kind == kRestored)
    {
        State.Suspended = false;
    }
    else if (event.Kind == kFocusLost)
    {
        State.LoseFocus();
        OnTextInputReset(event.Actual);
    }
#elif PG_PLATFORM_MACOS
    using enum window::EventKind;
    if (event.Actual.Id >= InputGeneration)
    {
        const bool newGeneration = event.Actual.Id != InputGeneration;
        const bool lost = event.Kind == kFocusLost || event.Kind == kMinimized || event.Kind == kSurfaceInvalidated;
        if (newGeneration || lost)
        {
            OnTextInputReset(event.Actual);
            State.Held.reset();
            MouseButtons.reset();
            ImeKeys.reset();
        }
        if (newGeneration)
        {
            TextGeneration = 0;
        }
        if (event.Kind == kCaptureLost)
        {
            MouseButtons.reset();
        }
        InputGeneration = event.Actual.Id;
        if (newGeneration || lost || event.Kind == kFocusGained || event.Kind == kRestored)
        {
            InputFocused = !lost && event.Actual.Focused && !event.Actual.Minimized;
        }
    }
#endif
    Push(event);
    return {};
}

void AppendInput(input::DeviceId device, const window::Metrics& metrics, input::EventPayload payload,
                 DesktopEvents& events)
{
    events.Push(input::Event{
        .Timestamp = std::chrono::steady_clock::now(),
        .DeviceId = device,
        .WindowId = metrics.Id,
        .Payload = std::move(payload),
    });
}
} // namespace pg::app::detail
