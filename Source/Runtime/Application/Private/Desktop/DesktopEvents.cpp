#include "DesktopEvents.h"
#include "DesktopDevice.h"
#include <InputEvent.h>
#include <Result.h>
#include <Window.h>
#include <chrono>
#ifdef __linux__
#include <cstddef>
#include <iterator>
#endif
#include <utility>
#include <vector>

namespace pg::app::detail
{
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
