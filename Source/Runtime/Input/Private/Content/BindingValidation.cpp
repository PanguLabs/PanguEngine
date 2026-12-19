#include "BindingSchema.h"
#include "MappingCodec.h"

#include <InputAction.h>
#include <InputEvent.h>
#include <InputMapping.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace pg::input::content
{
namespace
{
struct NamedControl
{
    std::string_view Name;
    BindingControl Control;
};

constexpr auto kControls = std::to_array<NamedControl>({
    {.Name = "Keyboard.A", .Control = PhysicalKey::kA},
    {.Name = "Keyboard.B", .Control = PhysicalKey::kB},
    {.Name = "Keyboard.C", .Control = PhysicalKey::kC},
    {.Name = "Keyboard.D", .Control = PhysicalKey::kD},
    {.Name = "Keyboard.E", .Control = PhysicalKey::kE},
    {.Name = "Keyboard.F", .Control = PhysicalKey::kF},
    {.Name = "Keyboard.G", .Control = PhysicalKey::kG},
    {.Name = "Keyboard.H", .Control = PhysicalKey::kH},
    {.Name = "Keyboard.I", .Control = PhysicalKey::kI},
    {.Name = "Keyboard.J", .Control = PhysicalKey::kJ},
    {.Name = "Keyboard.K", .Control = PhysicalKey::kK},
    {.Name = "Keyboard.L", .Control = PhysicalKey::kL},
    {.Name = "Keyboard.M", .Control = PhysicalKey::kM},
    {.Name = "Keyboard.N", .Control = PhysicalKey::kN},
    {.Name = "Keyboard.O", .Control = PhysicalKey::kO},
    {.Name = "Keyboard.P", .Control = PhysicalKey::kP},
    {.Name = "Keyboard.Q", .Control = PhysicalKey::kQ},
    {.Name = "Keyboard.R", .Control = PhysicalKey::kR},
    {.Name = "Keyboard.S", .Control = PhysicalKey::kS},
    {.Name = "Keyboard.T", .Control = PhysicalKey::kT},
    {.Name = "Keyboard.U", .Control = PhysicalKey::kU},
    {.Name = "Keyboard.V", .Control = PhysicalKey::kV},
    {.Name = "Keyboard.W", .Control = PhysicalKey::kW},
    {.Name = "Keyboard.X", .Control = PhysicalKey::kX},
    {.Name = "Keyboard.Y", .Control = PhysicalKey::kY},
    {.Name = "Keyboard.Z", .Control = PhysicalKey::kZ},
    {.Name = "Keyboard.Digit1", .Control = PhysicalKey::kDigit1},
    {.Name = "Keyboard.Digit2", .Control = PhysicalKey::kDigit2},
    {.Name = "Keyboard.Digit3", .Control = PhysicalKey::kDigit3},
    {.Name = "Keyboard.Digit4", .Control = PhysicalKey::kDigit4},
    {.Name = "Keyboard.Digit5", .Control = PhysicalKey::kDigit5},
    {.Name = "Keyboard.Digit6", .Control = PhysicalKey::kDigit6},
    {.Name = "Keyboard.Digit7", .Control = PhysicalKey::kDigit7},
    {.Name = "Keyboard.Digit8", .Control = PhysicalKey::kDigit8},
    {.Name = "Keyboard.Digit9", .Control = PhysicalKey::kDigit9},
    {.Name = "Keyboard.Digit0", .Control = PhysicalKey::kDigit0},
    {.Name = "Keyboard.Enter", .Control = PhysicalKey::kEnter},
    {.Name = "Keyboard.Escape", .Control = PhysicalKey::kEscape},
    {.Name = "Keyboard.Backspace", .Control = PhysicalKey::kBackspace},
    {.Name = "Keyboard.Tab", .Control = PhysicalKey::kTab},
    {.Name = "Keyboard.Space", .Control = PhysicalKey::kSpace},
    {.Name = "Keyboard.Minus", .Control = PhysicalKey::kMinus},
    {.Name = "Keyboard.Equal", .Control = PhysicalKey::kEqual},
    {.Name = "Keyboard.LeftBracket", .Control = PhysicalKey::kLeftBracket},
    {.Name = "Keyboard.RightBracket", .Control = PhysicalKey::kRightBracket},
    {.Name = "Keyboard.Backslash", .Control = PhysicalKey::kBackslash},
    {.Name = "Keyboard.NonUsHash", .Control = PhysicalKey::kNonUsHash},
    {.Name = "Keyboard.Semicolon", .Control = PhysicalKey::kSemicolon},
    {.Name = "Keyboard.Apostrophe", .Control = PhysicalKey::kApostrophe},
    {.Name = "Keyboard.Grave", .Control = PhysicalKey::kGrave},
    {.Name = "Keyboard.Comma", .Control = PhysicalKey::kComma},
    {.Name = "Keyboard.Period", .Control = PhysicalKey::kPeriod},
    {.Name = "Keyboard.Slash", .Control = PhysicalKey::kSlash},
    {.Name = "Keyboard.CapsLock", .Control = PhysicalKey::kCapsLock},
    {.Name = "Keyboard.F1", .Control = PhysicalKey::kF1},
    {.Name = "Keyboard.F2", .Control = PhysicalKey::kF2},
    {.Name = "Keyboard.F3", .Control = PhysicalKey::kF3},
    {.Name = "Keyboard.F4", .Control = PhysicalKey::kF4},
    {.Name = "Keyboard.F5", .Control = PhysicalKey::kF5},
    {.Name = "Keyboard.F6", .Control = PhysicalKey::kF6},
    {.Name = "Keyboard.F7", .Control = PhysicalKey::kF7},
    {.Name = "Keyboard.F8", .Control = PhysicalKey::kF8},
    {.Name = "Keyboard.F9", .Control = PhysicalKey::kF9},
    {.Name = "Keyboard.F10", .Control = PhysicalKey::kF10},
    {.Name = "Keyboard.F11", .Control = PhysicalKey::kF11},
    {.Name = "Keyboard.F12", .Control = PhysicalKey::kF12},
    {.Name = "Keyboard.PrintScreen", .Control = PhysicalKey::kPrintScreen},
    {.Name = "Keyboard.ScrollLock", .Control = PhysicalKey::kScrollLock},
    {.Name = "Keyboard.Pause", .Control = PhysicalKey::kPause},
    {.Name = "Keyboard.Insert", .Control = PhysicalKey::kInsert},
    {.Name = "Keyboard.Home", .Control = PhysicalKey::kHome},
    {.Name = "Keyboard.PageUp", .Control = PhysicalKey::kPageUp},
    {.Name = "Keyboard.Delete", .Control = PhysicalKey::kDelete},
    {.Name = "Keyboard.End", .Control = PhysicalKey::kEnd},
    {.Name = "Keyboard.PageDown", .Control = PhysicalKey::kPageDown},
    {.Name = "Keyboard.Right", .Control = PhysicalKey::kRight},
    {.Name = "Keyboard.Left", .Control = PhysicalKey::kLeft},
    {.Name = "Keyboard.Down", .Control = PhysicalKey::kDown},
    {.Name = "Keyboard.Up", .Control = PhysicalKey::kUp},
    {.Name = "Keyboard.LeftControl", .Control = PhysicalKey::kLeftControl},
    {.Name = "Keyboard.LeftShift", .Control = PhysicalKey::kLeftShift},
    {.Name = "Keyboard.LeftAlt", .Control = PhysicalKey::kLeftAlt},
    {.Name = "Keyboard.LeftGui", .Control = PhysicalKey::kLeftGui},
    {.Name = "Keyboard.RightControl", .Control = PhysicalKey::kRightControl},
    {.Name = "Keyboard.RightShift", .Control = PhysicalKey::kRightShift},
    {.Name = "Keyboard.RightAlt", .Control = PhysicalKey::kRightAlt},
    {.Name = "Keyboard.RightGui", .Control = PhysicalKey::kRightGui},
    {.Name = "Mouse.Left", .Control = MouseButton::kLeft},
    {.Name = "Mouse.Middle", .Control = MouseButton::kMiddle},
    {.Name = "Mouse.Right", .Control = MouseButton::kRight},
    {.Name = "Mouse.Back", .Control = MouseButton::kBack},
    {.Name = "Mouse.Forward", .Control = MouseButton::kForward},
    {.Name = "Mouse.Motion", .Control = MouseAxis::kMotion},
    {.Name = "Mouse.Wheel", .Control = MouseAxis::kWheel},
    {.Name = "Gamepad.FaceSouth", .Control = GamepadButton::kFaceSouth},
    {.Name = "Gamepad.FaceEast", .Control = GamepadButton::kFaceEast},
    {.Name = "Gamepad.FaceWest", .Control = GamepadButton::kFaceWest},
    {.Name = "Gamepad.FaceNorth", .Control = GamepadButton::kFaceNorth},
    {.Name = "Gamepad.LeftShoulder", .Control = GamepadButton::kLeftShoulder},
    {.Name = "Gamepad.RightShoulder", .Control = GamepadButton::kRightShoulder},
    {.Name = "Gamepad.LeftStickButton", .Control = GamepadButton::kLeftStick},
    {.Name = "Gamepad.RightStickButton", .Control = GamepadButton::kRightStick},
    {.Name = "Gamepad.DpadUp", .Control = GamepadButton::kDpadUp},
    {.Name = "Gamepad.DpadDown", .Control = GamepadButton::kDpadDown},
    {.Name = "Gamepad.DpadLeft", .Control = GamepadButton::kDpadLeft},
    {.Name = "Gamepad.DpadRight", .Control = GamepadButton::kDpadRight},
    {.Name = "Gamepad.Start", .Control = GamepadButton::kStart},
    {.Name = "Gamepad.Back", .Control = GamepadButton::kBack},
    {.Name = "Gamepad.Guide", .Control = GamepadButton::kGuide},
    {.Name = "Gamepad.LeftStick", .Control = GamepadStick::kLeftStick},
    {.Name = "Gamepad.RightStick", .Control = GamepadStick::kRightStick},
    {.Name = "Gamepad.LeftTrigger", .Control = GamepadTrigger::kLeftTrigger},
    {.Name = "Gamepad.RightTrigger", .Control = GamepadTrigger::kRightTrigger},
    {.Name = "Touch.Primary", .Control = TouchControl::kPrimary},
});

struct ControlTraits
{
    DeviceKind Device;
    ValueKind Type;
    Behavior Mode{Behavior::kState};
};

ControlTraits Traits(const BindingControl& control)
{
    if (std::holds_alternative<PhysicalKey>(control))
    {
        return {.Device = DeviceKind::kKeyboard, .Type = ValueKind::kBool};
    }
    if (std::holds_alternative<MouseButton>(control))
    {
        return {.Device = DeviceKind::kMouse, .Type = ValueKind::kBool};
    }
    if (std::holds_alternative<MouseAxis>(control))
    {
        return {.Device = DeviceKind::kMouse, .Type = ValueKind::kAxis2, .Mode = Behavior::kDelta};
    }
    if (std::holds_alternative<TouchControl>(control))
    {
        return {.Device = DeviceKind::kTouch, .Type = ValueKind::kBool};
    }
    if (std::holds_alternative<GamepadStick>(control))
    {
        return {.Device = DeviceKind::kGamepad, .Type = ValueKind::kAxis2};
    }
    if (std::holds_alternative<GamepadTrigger>(control))
    {
        return {.Device = DeviceKind::kGamepad, .Type = ValueKind::kFloat};
    }
    return {.Device = DeviceKind::kGamepad, .Type = ValueKind::kBool};
}

struct Violation
{
    std::string_view Field;
    std::string_view Reason;
};
using Check = std::expected<void, Violation>;

bool ValidComponent(Component component) { return component == Component::kX || component == Component::kY; }

Check CheckConversion(const Binding& binding, ValueKind input)
{
    auto produced = input;
    switch (binding.Convert)
    {
    case Conversion::kNone:
        break;
    case Conversion::kDigitalToAxis:
        if (input != ValueKind::kBool || binding.Action.Type == ValueKind::kBool)
        {
            return std::unexpected(
                Violation{.Field = "convert", .Reason = "DigitalToAxis requires a digital input and an axis output"});
        }
        produced = ValueKind::kFloat;
        break;
    case Conversion::kAxisToDigital:
        if (input != ValueKind::kFloat || binding.Action.Type != ValueKind::kBool)
        {
            return std::unexpected(
                Violation{.Field = "convert", .Reason = "AxisToDigital requires a single axis and a digital output"});
        }
        produced = ValueKind::kBool;
        break;
    default:
        return std::unexpected(Violation{.Field = "convert", .Reason = "unknown conversion"});
    }
    if (binding.OutputComponent)
    {
        if (!ValidComponent(*binding.OutputComponent) || produced != ValueKind::kFloat ||
            binding.Action.Type != ValueKind::kAxis2)
        {
            return std::unexpected(
                Violation{.Field = "outputComponent", .Reason = "expected a scalar contribution to a 2D axis"});
        }
        produced = ValueKind::kAxis2;
    }
    if (produced != binding.Action.Type)
    {
        return std::unexpected(
            Violation{.Field = "type", .Reason = "converted input does not match the declared output type"});
    }
    return {};
}

Check CheckParameters(const Binding& binding, ControlTraits traits)
{
    if (binding.Scale && (!std::isfinite(*binding.Scale) || binding.Action.Type == ValueKind::kBool))
    {
        return std::unexpected(
            Violation{.Field = "scale", .Reason = "scale must be finite and requires an axis output"});
    }
    if (binding.DeadZone && (traits.Device != DeviceKind::kGamepad || traits.Type == ValueKind::kBool ||
                             !std::isfinite(*binding.DeadZone) || *binding.DeadZone < 0.F || *binding.DeadZone >= 1.F))
    {
        return std::unexpected(
            Violation{.Field = "deadZone", .Reason = "expected a gamepad stick or trigger dead zone in [0,1)"});
    }
    if (binding.Convert == Conversion::kAxisToDigital)
    {
        if (!binding.Press || !std::isfinite(*binding.Press) || *binding.Press <= 0.F || *binding.Press > 1.F)
        {
            return std::unexpected(Violation{.Field = "press", .Reason = "expected a press threshold in (0,1]"});
        }
        if (!binding.Release || !std::isfinite(*binding.Release) || *binding.Release < 0.F ||
            *binding.Release >= *binding.Press)
        {
            return std::unexpected(
                Violation{.Field = "release", .Reason = "expected a release threshold in [0,press)"});
        }
    }
    else if (binding.Press || binding.Release)
    {
        return std::unexpected(
            Violation{.Field = binding.Press ? "press" : "release", .Reason = "thresholds require AxisToDigital"});
    }
    return {};
}

Check CheckBinding(const Binding& binding)
{
    if (binding.Action.Key.empty())
    {
        return std::unexpected(Violation{.Field = "action", .Reason = "action key is empty"});
    }
    const auto traits = Traits(binding.Control);
    if (traits.Device != binding.Device ||
        std::ranges::find(kControls, binding.Control, &NamedControl::Control) == kControls.end())
    {
        return std::unexpected(Violation{.Field = "control", .Reason = "unknown control or mismatched device prefix"});
    }
    if (traits.Mode != binding.Action.Mode ||
        (binding.Action.Type == ValueKind::kBool && binding.Action.Mode == Behavior::kDelta))
    {
        return std::unexpected(
            Violation{.Field = "behavior", .Reason = "control behavior differs from action behavior"});
    }
    auto input = traits.Type;
    if (binding.InputComponent)
    {
        if (!ValidComponent(*binding.InputComponent) || input != ValueKind::kAxis2)
        {
            return std::unexpected(
                Violation{.Field = "inputComponent", .Reason = "component selection requires a 2D input and X or Y"});
        }
        input = ValueKind::kFloat;
    }
    if (auto converted = CheckConversion(binding, input); !converted)
    {
        return converted;
    }
    return CheckParameters(binding, traits);
}
} // namespace

MappingError MakeMappingError(MappingId id, std::optional<std::size_t> index, std::string_view field,
                              std::string_view reason)
{
    std::string path;
    if (index)
    {
        path = "bindings[" + std::to_string(*index) + "]";
        if (!field.empty())
        {
            path += '.';
        }
    }
    path += field;
    return {.Id = id, .FieldPath = std::move(path), .BindingIndex = index, .Reason = std::string(reason)};
}

std::optional<BindingControl> FindControl(std::string_view name)
{
    const auto found = std::ranges::find(kControls, name, &NamedControl::Name);
    if (found == kControls.end())
    {
        return std::nullopt;
    }
    return found->Control;
}

std::string_view ControlName(const BindingControl& control)
{
    const auto found = std::ranges::find(kControls, control, &NamedControl::Control);
    return found == kControls.end() ? std::string_view{} : found->Name;
}

std::expected<void, MappingError> Validate(const MappingContext& mapping)
{
    if (mapping.Id == MappingId{})
    {
        return std::unexpected(MakeMappingError(mapping.Id, {}, "id", "mapping ID must be nonzero"));
    }
    std::map<std::string_view, std::pair<ValueKind, Behavior>> actions;
    std::map<BindingControl, unsigned int> usedComponents;
    for (std::size_t index = 0; index < mapping.Bindings.size(); ++index)
    {
        const auto& binding = mapping.Bindings.at(index);
        if (auto check = CheckBinding(binding); !check)
        {
            return std::unexpected(MakeMappingError(mapping.Id, index, check.error().Field, check.error().Reason));
        }
        const auto [action, inserted] =
            actions.try_emplace(binding.Action.Key, binding.Action.Type, binding.Action.Mode);
        if (!inserted && action->second != std::pair{binding.Action.Type, binding.Action.Mode})
        {
            const auto* const field = action->second.first != binding.Action.Type ? "type" : "behavior";
            return std::unexpected(
                MakeMappingError(mapping.Id, index, field, "inconsistent declaration of the same action"));
        }
        // 完整控件占用两个分量，单轴仅占自己的位，与写入的动作或输出分量无关。
        unsigned int mask = 3U;
        if (binding.InputComponent)
        {
            mask = *binding.InputComponent == Component::kX ? 1U : 2U;
        }
        auto& used = usedComponents[binding.Control];
        if ((used & mask) != 0U)
        {
            return std::unexpected(
                MakeMappingError(mapping.Id, index, "control", "duplicate or overlapping input component"));
        }
        used |= mask;
    }
    return {};
}
} // namespace pg::input::content
