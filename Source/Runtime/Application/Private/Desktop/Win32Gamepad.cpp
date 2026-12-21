#include "GamepadSource.h"
#include "InputEvent.h"
#include "Result.h"
#include "Win32Input.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <utility>
#include <winerror.h>
#include <xinput.h>

namespace pg::app::detail
{
namespace
{
using namespace input;
struct ButtonMask
{
    GamepadButton Button;
    std::uint16_t Mask;
};
constexpr std::array kButtons{
    ButtonMask{.Button = GamepadButton::kFaceSouth, .Mask = XINPUT_GAMEPAD_A},
    ButtonMask{.Button = GamepadButton::kFaceEast, .Mask = XINPUT_GAMEPAD_B},
    ButtonMask{.Button = GamepadButton::kFaceWest, .Mask = XINPUT_GAMEPAD_X},
    ButtonMask{.Button = GamepadButton::kFaceNorth, .Mask = XINPUT_GAMEPAD_Y},
    ButtonMask{.Button = GamepadButton::kLeftShoulder, .Mask = XINPUT_GAMEPAD_LEFT_SHOULDER},
    ButtonMask{.Button = GamepadButton::kRightShoulder, .Mask = XINPUT_GAMEPAD_RIGHT_SHOULDER},
    ButtonMask{.Button = GamepadButton::kLeftStick, .Mask = XINPUT_GAMEPAD_LEFT_THUMB},
    ButtonMask{.Button = GamepadButton::kRightStick, .Mask = XINPUT_GAMEPAD_RIGHT_THUMB},
    ButtonMask{.Button = GamepadButton::kDpadUp, .Mask = XINPUT_GAMEPAD_DPAD_UP},
    ButtonMask{.Button = GamepadButton::kDpadDown, .Mask = XINPUT_GAMEPAD_DPAD_DOWN},
    ButtonMask{.Button = GamepadButton::kDpadLeft, .Mask = XINPUT_GAMEPAD_DPAD_LEFT},
    ButtonMask{.Button = GamepadButton::kDpadRight, .Mask = XINPUT_GAMEPAD_DPAD_RIGHT},
    ButtonMask{.Button = GamepadButton::kStart, .Mask = XINPUT_GAMEPAD_START},
    ButtonMask{.Button = GamepadButton::kBack, .Mask = XINPUT_GAMEPAD_BACK},
};

float Normalize(std::int16_t value) noexcept { return static_cast<float>(value) / (value < 0 ? 32768.F : 32767.F); }

void VisitControls(const PadSample& previous, const PadSample& current, const auto& emit)
{
    const bool snapshot = !previous.Connected;
    for (const auto& [button, mask] : kButtons)
    {
        const bool down = (current.Buttons & mask) != 0;
        if (snapshot || down != ((previous.Buttons & mask) != 0))
        {
            emit(GamepadButtonEvent{.Button = button, .Down = down});
        }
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

void AppendChanges(DeviceId device, const PadSample& previous, const PadSample& current, DesktopEvents& events)
{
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
    if (!previous.Connected)
    {
        DeviceSample sample{
            .Kind = DeviceKind::kGamepad,
            .Name = current.Name,
            .VendorId = current.VendorId,
            .ProductId = current.ProductId,
            .Controls = {},
        };
        VisitControls(previous, current, [&](auto control) { sample.Controls.emplace_back(control); });
        append(DeviceConnectedEvent{std::move(sample)});
        return;
    }
    VisitControls(previous, current, append);
}
} // namespace

Result<PadSample> Win32GamepadSource::Read(std::uint32_t slot)
{
    XINPUT_STATE state{};
    const auto result = XInputGetState(slot, &state);
    if (result == ERROR_DEVICE_NOT_CONNECTED)
    {
        return PadSample{};
    }
    if (result != ERROR_SUCCESS)
    {
        return InputError(result);
    }
    const auto& pad = state.Gamepad;
    return PadSample{
        .Connected = true,
        .Buttons = pad.wButtons,
        .LeftStick = {.X = pad.sThumbLX, .Y = pad.sThumbLY},
        .RightStick = {.X = pad.sThumbRX, .Y = pad.sThumbRY},
        .LeftTrigger = pad.bLeftTrigger,
        .RightTrigger = pad.bRightTrigger,
        .Name = {},
    };
}

Status GamepadPump::Poll(GamepadSource& source, DesktopEvents& events)
{
    // 等四个槽位均采样成功再发布，避免重试丢失本轮先读到的变化。
    decltype(Previous) current{};
    for (std::uint32_t slot = 0; slot < Previous.size(); ++slot)
    {
        auto sample = source.Read(slot);
        if (!sample)
        {
            return std::unexpected(sample.error());
        }
        current.at(slot) = std::move(*sample);
    }
    for (std::uint32_t slot = 0; slot < current.size(); ++slot)
    {
        AppendChanges(16U + slot, Previous.at(slot), current.at(slot), events);
    }
    Previous = std::move(current);
    return {};
}
} // namespace pg::app::detail
