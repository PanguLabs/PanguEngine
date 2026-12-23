#include "DesktopEvents.h"
#include "GamepadSource.h"
#include <InputEvent.h>
#include <Result.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <utility>
#include <vector>

namespace pg::app::detail
{
namespace
{
using namespace input;

// 顺序与连接快照一致。
constexpr std::array kButtons{
    GamepadButton::kFaceSouth,    GamepadButton::kFaceEast,      GamepadButton::kFaceWest,  GamepadButton::kFaceNorth,
    GamepadButton::kLeftShoulder, GamepadButton::kRightShoulder, GamepadButton::kLeftStick, GamepadButton::kRightStick,
    GamepadButton::kDpadUp,       GamepadButton::kDpadDown,      GamepadButton::kDpadLeft,  GamepadButton::kDpadRight,
    GamepadButton::kStart,        GamepadButton::kBack,
};

float Normalize(std::int16_t value) noexcept { return static_cast<float>(value) / (value < 0 ? 32768.F : 32767.F); }

void VisitControls(const PadSample& previous, const PadSample& current, const auto& emit)
{
    const bool snapshot = !previous.Connected;
    for (const auto button : kButtons)
    {
        const auto mask = GamepadButtonMask(button);
        const bool down = (current.Buttons & mask) != 0;
        if (snapshot || down != ((previous.Buttons & mask) != 0))
        {
            emit(GamepadButtonEvent{.Button = button, .Down = down});
        }
    }
    // XInput 不提供 Guide，未按住时保持已有的连接快照格式。
    constexpr auto kGuideMask = GamepadButtonMask(GamepadButton::kGuide);
    const bool guide = (current.Buttons & kGuideMask) != 0;
    if (guide != ((previous.Buttons & kGuideMask) != 0))
    {
        emit(GamepadButtonEvent{.Button = GamepadButton::kGuide, .Down = guide});
    }
    const auto trigger = [&](GamepadTrigger id, std::uint8_t before, std::uint8_t after)
    {
        if (snapshot || before != after)
        {
            emit(GamepadTriggerEvent{.Trigger = id, .Value = static_cast<float>(after) / 255.F});
        }
    };
    trigger(GamepadTrigger::kLeftTrigger, previous.LeftTrigger, current.LeftTrigger);
    trigger(GamepadTrigger::kRightTrigger, previous.RightTrigger, current.RightTrigger);
    const auto stick = [&](GamepadStick id, PadStick before, PadStick after)
    {
        if (snapshot || before != after)
        {
            emit(GamepadStickEvent{.Stick = id, .Value = {.X = Normalize(after.X), .Y = Normalize(after.Y)}});
        }
    };
    stick(GamepadStick::kLeftStick, previous.LeftStick, current.LeftStick);
    stick(GamepadStick::kRightStick, previous.RightStick, current.RightStick);
}

void AppendChanges(DeviceId device, const PadSample& previous, const PadReport& report, DesktopEvents& events)
{
    const auto& current = report.Sample;
    const auto append = [&](EventPayload payload)
    {
        events.Push(Event{
            .Timestamp = std::chrono::steady_clock::now(),
            .DeviceId = device,
            .WindowId = {},
            .Payload = std::move(payload),
        });
    };
    if (!current.Connected)
    {
        if (previous.Connected)
        {
            append(DeviceDisconnectedEvent{});
        }
        return;
    }
    if (!previous.Connected || report.Baseline)
    {
        DeviceSample sample{
            .Kind = DeviceKind::kGamepad,
            .Name = current.Name,
            .VendorId = current.VendorId,
            .ProductId = current.ProductId,
            .Controls = {},
        };
        const PadSample empty;
        VisitControls(empty, current, [&](auto control) { sample.Controls.emplace_back(control); });
        append(DeviceConnectedEvent{std::move(sample)});
        return;
    }
    VisitControls(previous, current, append);
}
} // namespace

Result<std::vector<PadReport>> GamepadSource::ReadBatch()
{
    // 等四个槽位均采样成功再发布，避免重试丢失本轮先读到的变化。
    std::vector<PadReport> reports;
    reports.reserve(kGamepadSlotCount);
    for (std::uint32_t slot = 0; slot < kGamepadSlotCount; ++slot)
    {
        auto sample = Read(slot);
        if (!sample)
        {
            return std::unexpected(sample.error());
        }
        reports.push_back({.Slot = slot, .Sample = std::move(*sample)});
    }
    return reports;
}

Status GamepadPump::Poll(GamepadSource& source, DesktopEvents& events)
{
    auto reports = source.ReadBatch();
    if (!reports)
    {
        return std::unexpected(reports.error());
    }
    for (auto& report : *reports)
    {
        auto& previous = Previous.at(report.Slot);
        AppendChanges(16U + report.Slot, previous, report, events);
        previous = std::move(report.Sample);
    }
    return {};
}
} // namespace pg::app::detail
