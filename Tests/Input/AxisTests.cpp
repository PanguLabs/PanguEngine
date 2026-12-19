#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputFixture.h"
#include "InputMapping.h"
#include "InputSystem.h"
#include <array>
#include <cstddef>
#include <gtest/gtest.h>

namespace pg::input::test
{
namespace
{
using InputAxis = InputFixture;

TEST_F(InputAxis, Composition)
{
    Open({
        KeyAxis(PhysicalKey::kA, Component::kX, -1.F),
        KeyAxis(PhysicalKey::kD, Component::kX, 1.F),
        KeyAxis(PhysicalKey::kW, Component::kY, 1.F),
        StickAxis(Component::kY, Component::kY, 1.F, 0.F),
    });
    Key(PhysicalKey::kA, true);
    Key(PhysicalKey::kD, true);
    Key(PhysicalKey::kD, false);
    Key(PhysicalKey::kA, false);
    Key(PhysicalKey::kW, true);
    Send(GamepadStickEvent{.Value = {.X = 0.F, .Y = -0.5F}}, 2);
    Send(GamepadStickEvent{.Value = {.X = 0.F, .Y = 0.5F}}, 2);
    Key(PhysicalKey::kD, true);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    constexpr std::array kExpected{
        Axis2{.X = -1.F}, Axis2{.X = 0.F},  Axis2{.X = -1.F}, Axis2{.X = 0.F},
        Axis2{.Y = 1.F},  Axis2{.Y = 0.5F}, Axis2{.Y = 1.F},  Axis2{.X = 1.F, .Y = 1.F},
    };
    const auto changes = step->Changes(kMove);
    ASSERT_EQ(changes.size(), kExpected.size());
    std::size_t index{};
    for (const auto& change : changes)
    {
        EXPECT_EQ(change.Kind, ChangeKind::kValueChanged);
        EXPECT_EQ(std::get<Axis2>(change.Value), kExpected.at(index++));
    }
    EXPECT_EQ(step->Value(kMove), kExpected.back());
}

TEST_F(InputAxis, IndependentThresholds)
{
    auto binding = Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadTrigger::kRightTrigger);
    binding.Convert = Conversion::kAxisToDigital;
    binding.DeadZone = 0.F;
    binding.Press = 0.6F;
    binding.Release = 0.4F;
    Open({binding});
    constexpr std::array kValues{0.5F, 0.6F, 0.5F, 0.4F};
    constexpr std::array kHeld{false, true, true, false};
    for (std::size_t index = 0; index < kValues.size(); ++index)
    {
        Send(GamepadTriggerEvent{.Trigger = GamepadTrigger::kRightTrigger, .Value = kValues.at(index)});
        const auto step = System.BeginStep(Id);
        ASSERT_TRUE(step);
        EXPECT_EQ(step->Held(kInteract), kHeld.at(index));
        ASSERT_TRUE(System.EndStep(Id));
    }
    Send(GamepadTriggerEvent{.Trigger = GamepadTrigger::kRightTrigger, .Value = 0.6F});
    Send(GamepadTriggerEvent{.Trigger = GamepadTrigger::kRightTrigger, .Value = 0.5F}, 2);
    Send(GamepadTriggerEvent{.Trigger = GamepadTrigger::kRightTrigger, .Value = 0.4F});
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_FALSE(next->Held(kInteract));
}

TEST_F(InputAxis, RadialDeadZoneBeforeSelection)
{
    Open({StickAxis(Component::kX, Component::kX, 1.F, 0.5F), StickAxis(Component::kY, Component::kY, 1.F, 0.5F)});
    Send(GamepadStickEvent{.Value = {.X = 0.4F, .Y = 0.4F}});
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    const auto value = step->Value(kMove);
    EXPECT_NEAR(value.X, 0.0928932F, 1e-5F);
    EXPECT_NEAR(value.Y, 0.0928932F, 1e-5F);
    EXPECT_EQ(std::get<GamepadStickEvent>(step->RawEvents().front().Payload).Value.X, 0.4F);
}

TEST_F(InputAxis, OpposingComponentsInOneSample)
{
    Open({StickAxis(Component::kX, Component::kX, 1.F, 0.F), StickAxis(Component::kY, Component::kX, -1.F, 0.F)});
    Send(GamepadStickEvent{.Value = {.X = 0.5F, .Y = 0.5F}});
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    const auto step = *first;
    EXPECT_TRUE(step.Changes(kMove).empty());
    EXPECT_FALSE(step.Held(kMove));
}

TEST_F(InputAxis, ChangesAndInvertedScale)
{
    auto yaw = Bind(Describe(kYaw), DeviceKind::kGamepad, GamepadStick::kRightStick);
    yaw.InputComponent = Component::kX;
    yaw.Scale = -0.5F;
    yaw.DeadZone = 0.F;
    Open({yaw});
    for (const float x : {0.F, 0.8F, 0.3F, 0.F})
    {
        Send(GamepadStickEvent{.Stick = GamepadStick::kRightStick, .Value = {.X = x, .Y = 0.F}});
    }
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    const auto changes = step->Changes(kYaw);
    constexpr std::array kExpected{-0.4F, -0.15F, 0.F};
    ASSERT_EQ(changes.size(), kExpected.size());
    std::size_t index{};
    for (const auto& change : changes)
    {
        EXPECT_EQ(change.Kind, ChangeKind::kValueChanged);
        EXPECT_NEAR(std::get<float>(change.Value), kExpected.at(index++), 1e-5F);
    }
    EXPECT_FALSE(step->Held(kYaw));
}

TEST_F(InputAxis, ClampAfterSummingAllSources)
{
    Open({KeyAxis(PhysicalKey::kA, Component::kX, -2.F), KeyAxis(PhysicalKey::kD, Component::kX, 1.F)});
    Key(PhysicalKey::kA, true);
    Key(PhysicalKey::kD, true);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    EXPECT_EQ(step->Value(kMove).X, -1.F);
    EXPECT_EQ(step->Changes(kMove).size(), 1U);
    ASSERT_TRUE(System.EndStep(Id));
    Key(PhysicalKey::kA, false);
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->Value(kMove).X, 1.F);
}

TEST_F(InputAxis, CrossLayerChangesFollowFirstParticipatingBinding)
{
    constexpr Action<float, Behavior::kState> kPitch{"game.pitch"};
    auto yaw = Bind(Describe(kYaw), DeviceKind::kGamepad, GamepadStick::kLeftStick);
    yaw.InputComponent = Component::kX;
    yaw.DeadZone = 0.F;
    auto pitch = yaw;
    pitch.Action = Describe(kPitch);
    pitch.InputComponent = Component::kY;
    const std::array mappings{
        MappingContext{.Id = {.Bytes = {1}}, .Bindings = {StickAxis(Component::kX, Component::kX, 1.F, 0.F)}},
        MappingContext{.Id = {.Bytes = {2}}, .Bindings = {pitch, yaw}},
    };
    const std::array initial{MappingActivation{.Id = mappings.front().Id}, MappingActivation{.Id = mappings.back().Id}};
    const auto context = System.CreateContext(mappings, initial);
    ASSERT_TRUE(context);
    Id = *context;
    ASSERT_TRUE(System.SetFocus(Id));
    Send(GamepadStickEvent{.Value = {.X = 0.5F, .Y = 0.5F}});
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    const auto changes = step->Changes();
    ASSERT_EQ(changes.size(), 3U);
    EXPECT_EQ(changes.front().Key, kPitch.Key);
    EXPECT_EQ(changes.subspan(1).front().Key, kYaw.Key);
    EXPECT_EQ(changes.back().Key, kMove.Key);
}
} // namespace
} // namespace pg::input::test
