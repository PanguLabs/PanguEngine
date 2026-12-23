#include "DesktopDevice.h"
#include "DesktopEvents.h"
#include "NativeView.h"
#include <InputAction.h>
#include <InputEvent.h>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <linux/input-event-codes.h>
#include <optional>
#include <utility>
#include <variant>

namespace pg::app::detail
{
namespace
{
[[nodiscard]] std::optional<input::MouseButton> TranslateButton(std::uint32_t code)
{
    using enum input::MouseButton;
    switch (code)
    {
    case BTN_LEFT:
        return kLeft;
    case BTN_MIDDLE:
        return kMiddle;
    case BTN_RIGHT:
        return kRight;
    case BTN_SIDE:
    case BTN_BACK:
        return kBack;
    case BTN_EXTRA:
    case BTN_FORWARD:
        return kForward;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] float ScrollSteps(const window::detail::PointerAxis& axis)
{
    constexpr float kUnitsPerStep = 120;
    constexpr float kLogicalUnitsPerStep = 10;
    if (axis.Value120)
    {
        return static_cast<float>(*axis.Value120) / kUnitsPerStep;
    }
    if (axis.Steps)
    {
        return static_cast<float>(*axis.Steps);
    }
    return axis.Distance / kLogicalUnitsPerStep;
}
} // namespace

void DesktopEvents::OnPointer(const window::detail::PointerSample& pointer, const window::Metrics& metrics)
{
    using namespace window::detail;
    const auto append = [&](input::EventPayload data) { AppendInput(kMouseDevice, metrics, std::move(data), *this); };
    std::visit(
        [&]<typename Sample>(const Sample& sample)
        {
            if constexpr (std::same_as<Sample, PointerPosition>)
            {
                append(input::MousePositionEvent{.Position = {.X = sample.Position.X, .Y = sample.Position.Y}});
            }
            else if constexpr (std::same_as<Sample, PointerButton>)
            {
                if (const auto button = TranslateButton(sample.Code))
                {
                    append(input::MouseButtonEvent{.Button = *button, .Down = sample.Down});
                }
            }
            else if constexpr (std::same_as<Sample, PointerRelative>)
            {
                if (metrics.Relative)
                {
                    append(input::MouseMotionEvent{.Delta = {.X = sample.Delta.X, .Y = sample.Delta.Y}});
                }
            }
            else if constexpr (std::same_as<Sample, PointerScrollBegin>)
            {
                PendingScroll = Pending.size();
                append(input::MouseWheelEvent{});
            }
            else if constexpr (std::same_as<Sample, PointerScroll>)
            {
                // Wayland 的纵向正值朝下。Input 与其他桌面宿主一致，朝上为正。
                const input::Axis2 delta{.X = ScrollSteps(sample.Horizontal), .Y = -ScrollSteps(sample.Vertical)};
                if (const auto index = std::exchange(PendingScroll, std::nullopt))
                {
                    if (delta == input::Axis2{})
                    {
                        Pending.erase(Pending.begin() + static_cast<std::ptrdiff_t>(*index));
                    }
                    else
                    {
                        auto& event = std::get<input::Event>(Pending.at(*index));
                        std::get<input::MouseWheelEvent>(event.Payload).Delta = delta;
                    }
                }
            }
            else if constexpr (std::same_as<Sample, PointerAdded>)
            {
                append(input::DeviceConnectedEvent{
                    .Sample = {.Kind = input::DeviceKind::kMouse, .Name = "Wayland pointer", .Controls = {}},
                });
            }
            else if constexpr (std::same_as<Sample, PointerRemoved>)
            {
                append(input::DeviceDisconnectedEvent{});
            }
        },
        pointer);
}
} // namespace pg::app::detail
