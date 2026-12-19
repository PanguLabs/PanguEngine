#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputFixture.h"
#include "InputMapping.h"
#include <gtest/gtest.h>
#include <optional>
#include <variant>

namespace pg::input::test
{
namespace
{
using InputLifecycle = InputFixture;
constexpr Action<bool, Behavior::kState> kPointer{"game.pointer"};

Binding InteractKey() { return Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE); }
Binding PointerButton() { return Bind(Describe(kPointer), DeviceKind::kMouse, MouseButton::kLeft); }
Binding Motion() { return Bind(Describe(kLook), DeviceKind::kMouse, MouseAxis::kMotion); }

TEST_F(InputLifecycle, FirstTermination)
{
    Open({PointerButton(), InteractKey(), Motion()});
    Send(MouseButtonEvent{.Down = true});
    Key(PhysicalKey::kE, true);
    const auto held = System.BeginStep(Id);
    ASSERT_TRUE(held);
    EXPECT_TRUE(held->Held(kPointer));
    EXPECT_TRUE(held->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
    Send(MouseMotionEvent{{.X = 4.F}});
    ASSERT_TRUE(System.LoseCapture(Id));
    ASSERT_TRUE(System.SetFocus(std::nullopt));
    ASSERT_TRUE(System.SetSuspended(Id, true));
    Key(PhysicalKey::kE, false);
    ASSERT_TRUE(System.SetSuspended(Id, false));
    ASSERT_TRUE(System.SetFocus(Id));
    const auto result = System.BeginStep(Id);
    ASSERT_TRUE(result);
    const auto step = *result;
    ASSERT_EQ(step.Changes().size(), 2U);
    EXPECT_EQ(step.Changes().front().Key, kPointer.Key);
    EXPECT_EQ(step.Changes().front().Reason, CancelReason::kCaptureLost);
    EXPECT_EQ(step.Changes().back().Key, kInteract.Key);
    EXPECT_EQ(step.Changes().back().Reason, CancelReason::kFocusLost);
    EXPECT_EQ(step.Value(kLook), Axis2{});
    EXPECT_TRUE(step.RawEvents().empty());
    ASSERT_TRUE(System.EndStep(Id));
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Changes().empty());
}

TEST_F(InputLifecycle, SuspendDropsUndeliveredAndKeepsOriginalRelease)
{
    Open({
        PointerButton(),
        InteractKey(),
        Motion(),
        KeyAxis(PhysicalKey::kA, Component::kX, -1.F),
        KeyAxis(PhysicalKey::kD, Component::kX, 1.F),
    });
    Send(MouseButtonEvent{.Down = true});
    Key(PhysicalKey::kE, true);
    ASSERT_TRUE(System.BeginStep(Id));
    ASSERT_TRUE(System.EndStep(Id));
    Key(PhysicalKey::kE, false);
    Key(PhysicalKey::kE, true);
    Key(PhysicalKey::kA, true);
    Key(PhysicalKey::kD, true);
    Send(MouseMotionEvent{{.X = 4.F}});
    ASSERT_TRUE(System.SetSuspended(Id, true));
    Key(PhysicalKey::kA, false);
    Key(PhysicalKey::kE, false);
    ASSERT_TRUE(System.SetSuspended(Id, false));
    Key(PhysicalKey::kD, false);
    Key(PhysicalKey::kE, true);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    ASSERT_EQ(step->Changes().size(), 3U);
    EXPECT_EQ(step->Changes().front().Kind, ChangeKind::kReleased);
    EXPECT_EQ(step->Changes().front().Key, kInteract.Key);
    EXPECT_EQ(step->Changes().subspan(1).front().Reason, CancelReason::kSessionSuspended);
    EXPECT_EQ(step->Changes().back().Kind, ChangeKind::kPressed);
    EXPECT_FALSE(step->Held(kMove));
    EXPECT_EQ(step->Value(kLook), Axis2{});
    EXPECT_TRUE(step->Held(kInteract));
    EXPECT_TRUE(step->Changes(kMove).empty());
}

TEST_F(InputLifecycle, FocusPreservesPriorEventsAndGatesHeldControls)
{
    Open({InteractKey(), Motion(), StickAxis(Component::kX, Component::kX, 1.F, 0.2F)});
    Key(PhysicalKey::kE, true);
    Send(MouseMotionEvent{{.X = 3.F}});
    ASSERT_TRUE(System.SetFocus(std::nullopt));
    Key(PhysicalKey::kW, true);
    Send(GamepadStickEvent{.Value = {.X = 1.F}});
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    ASSERT_EQ(first->RawEvents().size(), 2U);
    ASSERT_EQ(first->Changes().size(), 3U);
    EXPECT_EQ(first->Changes().back().Reason, CancelReason::kFocusLost);
    EXPECT_EQ(first->Value(kLook).X, 3.F);
    ASSERT_TRUE(System.EndStep(Id));
    ASSERT_TRUE(System.SetFocus(Id));
    Key(PhysicalKey::kE, true);
    Send(GamepadStickEvent{.Value = {.X = 0.8F}});
    const auto gated = System.BeginStep(Id);
    ASSERT_TRUE(gated);
    EXPECT_TRUE(gated->Changes().empty());
    ASSERT_TRUE(System.EndStep(Id));
    Send(GamepadStickEvent{.Value = {.X = 0.1F}});
    Send(GamepadStickEvent{.Value = {.X = 1.F}});
    Key(PhysicalKey::kE, false);
    Key(PhysicalKey::kE, true);
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Held(kInteract));
    EXPECT_TRUE(next->Held(kMove));
}

TEST_F(InputLifecycle, ReconnectHeld)
{
    Open({
        InteractKey(),
        Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth),
        StickAxis(Component::kX, Component::kX, 1.F, 0.2F),
    });
    Key(PhysicalKey::kE, true);
    Send(GamepadButtonEvent{.Down = true}, 2);
    Send(GamepadButtonEvent{.Down = true}, 3);
    Send(DeviceDisconnectedEvent{}, 2);
    Key(PhysicalKey::kE, false);
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    const auto step = *first;
    EXPECT_TRUE(step.Held(kInteract));
    EXPECT_FALSE(step.Canceled(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
    Send(DeviceDisconnectedEvent{}, 3);
    const GamepadButtonEvent down{.Down = true};
    const GamepadStickEvent deflected{.Value = {.X = 0.8F}};
    Send(DeviceConnectedEvent{{.Kind = DeviceKind::kGamepad, .Name = "pad", .Controls = {down, deflected}}}, 3);
    Send(down, 3);
    Send(deflected, 3);
    const auto gated = System.BeginStep(Id);
    ASSERT_TRUE(gated);
    ASSERT_EQ(gated->Changes().size(), 1U);
    EXPECT_EQ(gated->Changes().front().Reason, CancelReason::kDeviceDisconnected);
    EXPECT_FALSE(gated->Held(kInteract));
    EXPECT_FALSE(gated->Held(kMove));
    ASSERT_TRUE(System.EndStep(Id));
    Send(GamepadButtonEvent{.Down = false}, 3);
    Send(GamepadStickEvent{.Value = {.X = 0.1F}}, 3);
    Send(down, 3);
    Send(deflected, 3);
    const auto ready = System.BeginStep(Id);
    ASSERT_TRUE(ready);
    ASSERT_EQ(ready->RawEvents().size(), 4U);
    const auto* firstButton = std::get_if<GamepadButtonEvent>(&ready->RawEvents().front().Payload);
    ASSERT_NE(firstButton, nullptr);
    EXPECT_FALSE(firstButton->Down);
    EXPECT_TRUE(ready->Held(kInteract));
    EXPECT_TRUE(ready->Held(kMove));
    ASSERT_TRUE(System.EndStep(Id));
    const auto editor = System.CreateContext({}, {});
    ASSERT_TRUE(editor);
    ASSERT_TRUE(System.SetFocus(*editor));
    Send(GamepadButtonEvent{.Down = false}, 3);
    Send(down, 3);
    const auto isolated = System.BeginStep(Id);
    ASSERT_TRUE(isolated);
    EXPECT_FALSE(isolated->Held(kInteract));
    EXPECT_TRUE(isolated->RawEvents().empty());
}

TEST_F(InputLifecycle, ReconnectHeldButtonKeepsRawRelease)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    constexpr DeviceId kPad = 3;
    const GamepadButtonEvent held{.Down = true};
    Send(DeviceDisconnectedEvent{}, kPad);
    Send(DeviceConnectedEvent{{.Kind = DeviceKind::kGamepad, .Name = "pad", .Controls = {held}}}, kPad);
    Send(GamepadButtonEvent{.Down = false}, kPad);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    const auto raw = step->RawEvents();
    ASSERT_EQ(raw.size(), 3U);
    EXPECT_TRUE(std::holds_alternative<DeviceDisconnectedEvent>(raw.front().Payload));
    EXPECT_TRUE(std::holds_alternative<DeviceConnectedEvent>(raw.subspan(1).front().Payload));
    const auto& release = raw.back();
    EXPECT_EQ(release.Sequence, raw.front().Sequence + 2);
    EXPECT_EQ(release.Sequence, raw.subspan(1).front().Sequence + 1);
    EXPECT_EQ(release.DeviceId, kPad);
    const auto* button = std::get_if<GamepadButtonEvent>(&release.Payload);
    ASSERT_NE(button, nullptr);
    EXPECT_EQ(button->Button, GamepadButton::kFaceSouth);
    EXPECT_FALSE(button->Down);
    EXPECT_FALSE(step->Pressed(kInteract));
    EXPECT_FALSE(step->Released(kInteract));
    EXPECT_FALSE(step->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
    Send(GamepadButtonEvent{.Down = true}, kPad);
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Pressed(kInteract));
}

TEST_F(InputLifecycle, PairedReleaseOfUnroutedPressStaysOutsideGame)
{
    Open({InteractKey()});
    ASSERT_TRUE(System.SetFocus(std::nullopt));
    Key(PhysicalKey::kE, true);
    ASSERT_TRUE(System.SetFocus(Id));
    Key(PhysicalKey::kE, false);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    EXPECT_TRUE(step->RawEvents().empty());
    EXPECT_TRUE(step->Changes().empty());
}

TEST_F(InputLifecycle, UnroutedReleaseCleansOwnerAndNeutralReconnectDropsOldGate)
{
    Open({InteractKey()});
    Key(PhysicalKey::kE, true);
    ASSERT_TRUE(System.Submit({.Timestamp = {},
                               .DeviceId = 1,
                               .WindowId = {},
                               .Payload = KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = false}},
                              std::nullopt));
    const auto released = System.BeginStep(Id);
    ASSERT_TRUE(released);
    EXPECT_TRUE(released->Released(kInteract));
    EXPECT_FALSE(released->Held(kInteract));
    EXPECT_EQ(released->RawEvents().size(), 1U);
    ASSERT_TRUE(System.EndStep(Id));
    Key(PhysicalKey::kE, true);
    ASSERT_TRUE(System.SetFocus(std::nullopt));
    ASSERT_TRUE(System.SetFocus(Id));
    Send(DeviceDisconnectedEvent{});
    Send(DeviceConnectedEvent{{.Kind = DeviceKind::kKeyboard, .Name = "keyboard", .Controls = {}}});
    Key(PhysicalKey::kE, true);
    const auto reconnected = System.BeginStep(Id);
    ASSERT_TRUE(reconnected);
    EXPECT_TRUE(reconnected->Held(kInteract));
}
} // namespace
} // namespace pg::input::test
