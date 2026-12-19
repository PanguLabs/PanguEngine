#pragma once

#include <InputAction.h>
#include <InputEvent.h>

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace pg::input
{
struct MappingId
{
    std::array<std::uint8_t, 16> Bytes{};
    auto operator<=>(const MappingId&) const = default;
};

struct MappingActivation
{
    MappingId Id;
    std::int32_t Priority{};
};

enum class MouseAxis : std::uint8_t
{
    kMotion,
    kWheel,
};
enum class TouchControl : std::uint8_t
{
    kPrimary,
};
using BindingControl =
    std::variant<PhysicalKey, MouseButton, MouseAxis, GamepadButton, GamepadStick, GamepadTrigger, TouchControl>;
enum class Component : std::uint8_t
{
    kX,
    kY,
};
enum class Conversion : std::uint8_t
{
    kNone,
    kDigitalToAxis,
    kAxisToDigital,
};

struct Binding
{
    ActionDefinition Action;
    DeviceKind Device{};
    BindingControl Control;
    bool Consume{};
    std::optional<Component> InputComponent;
    std::optional<Component> OutputComponent;
    Conversion Convert{};
    // 保留字段存在性，显式配置默认值同样要通过适用性校验。
    std::optional<float> Scale;
    std::optional<float> DeadZone;
    std::optional<float> Press;
    std::optional<float> Release;
};
struct MappingContext
{
    MappingId Id;
    bool Block{};
    std::vector<Binding> Bindings;
};
} // namespace pg::input
