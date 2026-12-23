#include "GamepadSource.h"
#include "Win32Input.h"
#include <InputEvent.h>
#include <Result.h>
#include <array>
#include <cstdint>
#include <winerror.h>
#include <xinput.h>

namespace pg::app::detail
{
namespace
{
struct ButtonMapping
{
    input::GamepadButton Button;
    std::uint16_t Mask;
};

using enum input::GamepadButton;
constexpr std::array kButtonMappings{
    ButtonMapping{.Button = kFaceSouth, .Mask = XINPUT_GAMEPAD_A},
    ButtonMapping{.Button = kFaceEast, .Mask = XINPUT_GAMEPAD_B},
    ButtonMapping{.Button = kFaceWest, .Mask = XINPUT_GAMEPAD_X},
    ButtonMapping{.Button = kFaceNorth, .Mask = XINPUT_GAMEPAD_Y},
    ButtonMapping{.Button = kLeftShoulder, .Mask = XINPUT_GAMEPAD_LEFT_SHOULDER},
    ButtonMapping{.Button = kRightShoulder, .Mask = XINPUT_GAMEPAD_RIGHT_SHOULDER},
    ButtonMapping{.Button = kLeftStick, .Mask = XINPUT_GAMEPAD_LEFT_THUMB},
    ButtonMapping{.Button = kRightStick, .Mask = XINPUT_GAMEPAD_RIGHT_THUMB},
    ButtonMapping{.Button = kDpadUp, .Mask = XINPUT_GAMEPAD_DPAD_UP},
    ButtonMapping{.Button = kDpadDown, .Mask = XINPUT_GAMEPAD_DPAD_DOWN},
    ButtonMapping{.Button = kDpadLeft, .Mask = XINPUT_GAMEPAD_DPAD_LEFT},
    ButtonMapping{.Button = kDpadRight, .Mask = XINPUT_GAMEPAD_DPAD_RIGHT},
    ButtonMapping{.Button = kStart, .Mask = XINPUT_GAMEPAD_START},
    ButtonMapping{.Button = kBack, .Mask = XINPUT_GAMEPAD_BACK},
};

[[nodiscard]] std::uint16_t ConvertButtons(std::uint16_t nativeButtons)
{
    std::uint16_t buttons{};
    for (const auto& [button, mask] : kButtonMappings)
    {
        if ((nativeButtons & mask) != 0)
        {
            buttons |= GamepadButtonMask(button);
        }
    }
    return buttons;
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
        .Buttons = ConvertButtons(pad.wButtons),
        .LeftStick = {.X = pad.sThumbLX, .Y = pad.sThumbLY},
        .RightStick = {.X = pad.sThumbRX, .Y = pad.sThumbRY},
        .LeftTrigger = pad.bLeftTrigger,
        .RightTrigger = pad.bRightTrigger,
        .Name = {},
    };
}
} // namespace pg::app::detail
