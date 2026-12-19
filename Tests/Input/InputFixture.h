#pragma once

#include <InputSystem.h>
#include <gtest/gtest.h>

#include <array>
#include <utility>
#include <vector>

namespace pg::input::test
{
inline constexpr Action<bool, Behavior::kState> kInteract{"game.interact"};
inline constexpr Action<Axis2, Behavior::kDelta> kLook{"game.look"};
inline constexpr Action<Axis2, Behavior::kState> kMove{"game.move"};
inline constexpr Action<float, Behavior::kState> kYaw{"game.yaw"};

inline Binding Bind(ActionDefinition action, DeviceKind device, BindingControl control)
{
    Binding binding{};
    binding.Action = std::move(action);
    binding.Device = device;
    binding.Control = control;
    return binding;
}

inline Binding KeyAxis(PhysicalKey key, Component target, float scale)
{
    auto binding = Bind(Describe(kMove), DeviceKind::kKeyboard, key);
    binding.OutputComponent = target;
    binding.Convert = Conversion::kDigitalToAxis;
    binding.Scale = scale;
    return binding;
}

inline Binding StickAxis(Component source, Component target, float scale, float deadZone)
{
    auto binding = Bind(Describe(kMove), DeviceKind::kGamepad, GamepadStick::kLeftStick);
    binding.InputComponent = source;
    binding.OutputComponent = target;
    binding.Scale = scale;
    binding.DeadZone = deadZone;
    return binding;
}

struct InputFixture : ::testing::Test
{
    void Open(std::vector<Binding> bindings)
    {
        const MappingContext mapping{.Id = {.Bytes = {1}}, .Bindings = std::move(bindings)};
        const std::array initial{MappingActivation{.Id = mapping.Id, .Priority = 0}};
        const auto result = System.CreateContext(std::span{&mapping, 1U}, initial);
        ASSERT_TRUE(result.has_value());
        Id = *result;
        ASSERT_TRUE(System.SetFocus(Id));
    }

    void Send(EventPayload payload, DeviceId device = 1, int time = 0)
    {
        ASSERT_TRUE(System.Submit({.Timestamp = std::chrono::steady_clock::time_point{std::chrono::milliseconds{time}},
                                   .DeviceId = device,
                                   .WindowId = {},
                                   .Payload = std::move(payload)},
                                  Id));
    }

    void Key(PhysicalKey key, bool down) { Send(KeyEvent{.Physical = key, .Logical = {}, .Down = down}); }

    InputSystem System;
    ContextId Id{};
};
} // namespace pg::input::test
