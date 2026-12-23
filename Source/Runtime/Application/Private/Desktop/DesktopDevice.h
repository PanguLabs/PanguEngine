#pragma once

#include <InputEvent.h>

namespace pg::window
{
struct Metrics;
} // namespace pg::window

namespace pg::app::detail
{
class DesktopEvents;

inline constexpr input::DeviceId kKeyboardDevice = 1;
inline constexpr input::DeviceId kMouseDevice = 2;

void AppendInput(input::DeviceId device, const window::Metrics& metrics, input::EventPayload payload,
                 DesktopEvents& events);
} // namespace pg::app::detail
