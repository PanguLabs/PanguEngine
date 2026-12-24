#include "DesktopDevice.h"
#include "DesktopEvents.h"
#include "NativeView.h"
#include <InputEvent.h>
#include <Window.h>
#include <array>

namespace pg::app::detail
{
void DesktopEvents::OnSample(const window::detail::PointerMotion& motion, const window::Metrics& metrics)
{
    if (metrics.Relative)
    {
        if (motion.Delta.X != 0.0F || motion.Delta.Y != 0.0F)
        {
            AppendInput(kMouseDevice, metrics,
                        input::MouseMotionEvent{.Delta = {.X = motion.Delta.X, .Y = motion.Delta.Y}}, *this);
        }
    }
    else
    {
        AppendInput(kMouseDevice, metrics,
                    input::MousePositionEvent{.Position = {.X = motion.Position.X, .Y = motion.Position.Y}}, *this);
    }
}

void DesktopEvents::OnSample(const window::detail::PointerButton& button, const window::Metrics& metrics)
{
    using enum input::MouseButton;
    constexpr std::array kButtonMap{kLeft, kRight, kMiddle, kBack, kForward};
    if (button.Number >= kButtonMap.size() || MouseButtons.test(button.Number) == button.Down)
    {
        return;
    }
    MouseButtons.set(button.Number, button.Down);
    AppendInput(kMouseDevice, metrics,
                input::MouseButtonEvent{.Button = kButtonMap.at(button.Number), .Down = button.Down}, *this);
}

void DesktopEvents::OnSample(const window::detail::PointerScroll& scroll, const window::Metrics& metrics)
{
    if (scroll.Delta.X != 0.0F || scroll.Delta.Y != 0.0F)
    {
        AppendInput(kMouseDevice, metrics, input::MouseWheelEvent{.Delta = {.X = scroll.Delta.X, .Y = scroll.Delta.Y}},
                    *this);
    }
}
} // namespace pg::app::detail
