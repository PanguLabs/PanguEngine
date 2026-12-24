#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputFixture.h"
#include "InputMapping.h"
#include "InputSystem.h"
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <variant>

namespace pg::input::test
{
namespace
{
constexpr Action<bool, Behavior::kState> kOther{"game.other"};

struct InputTouch : InputFixture
{
    void OpenTouch()
    {
        Open({
            Bind(Describe(kInteract), DeviceKind::kTouch, TouchControl::kPrimary),
            Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE),
            Bind(Describe(kOther), DeviceKind::kKeyboard, PhysicalKey::kA),
            Bind(Describe(kOther), DeviceKind::kMouse, MouseButton::kLeft),
        });
    }
    void Touch(std::uint64_t contact, TouchPhase phase, DeviceId device = 1)
    {
        Send(TouchEvent{.Contact = contact, .Phase = phase, .Position = {.X = 2.F}}, device);
    }
};

TEST_F(InputTouch, PrimaryGroup)
{
    OpenTouch();
    Touch(1, TouchPhase::kStart);
    Touch(1, TouchPhase::kStart, 2);
    Touch(1, TouchPhase::kMove, 2);
    Touch(1, TouchPhase::kEnd);
    Touch(3, TouchPhase::kStart);
    Touch(1, TouchPhase::kEnd, 2);
    ASSERT_TRUE(System.Submit({.Timestamp = {},
                               .DeviceId = 4,
                               .WindowId = {},
                               .Payload = MouseButtonEvent{.Down = true},
                               .SynthesizedFromTouch = true},
                              Id));
    Touch(3, TouchPhase::kEnd);
    Touch(1, TouchPhase::kStart);
    const auto group = System.BeginStep(Id);
    ASSERT_TRUE(group);
    EXPECT_EQ(group->PressCount(kInteract), 2U);
    EXPECT_TRUE(group->Held(kInteract));
    EXPECT_FALSE(group->Pressed(kOther));
    ASSERT_EQ(group->RawEvents().size(), 8U);
    for (const auto& event : group->RawEvents())
    {
        ASSERT_TRUE(std::holds_alternative<TouchEvent>(event.Payload));
    }
    EXPECT_EQ(group->RawEvents().subspan(2).front().DeviceId, 2U);
    EXPECT_EQ(std::get<TouchEvent>(group->RawEvents().subspan(2).front().Payload).Phase, TouchPhase::kMove);
    ASSERT_TRUE(System.EndStep(Id));
    ASSERT_TRUE(System.SetSuspended(Id, true));
    Touch(8, TouchPhase::kStart);
    ASSERT_TRUE(System.SetSuspended(Id, false));
    Touch(1, TouchPhase::kMove);
    Touch(8, TouchPhase::kEnd);
    Touch(9, TouchPhase::kStart);
    const auto resumed = System.BeginStep(Id);
    ASSERT_TRUE(resumed);
    EXPECT_EQ(resumed->PressCount(kInteract), 1U);
    ASSERT_EQ(resumed->RawEvents().size(), 1U);
    EXPECT_EQ(std::get<TouchEvent>(resumed->RawEvents().front().Payload).Contact, 9U);
}

TEST_F(InputTouch, CancelPending)
{
    OpenTouch();
    for (const bool release : {false, true})
    {
        Touch(1, TouchPhase::kStart);
        Key(PhysicalKey::kA, true);
        Key(PhysicalKey::kE, true);
        if (release)
        {
            Key(PhysicalKey::kE, false);
        }
        Touch(1, TouchPhase::kCancel);
        const auto view = System.BeginStep(Id);
        ASSERT_TRUE(view);
        const auto step = *view;
        EXPECT_EQ(step.PressCount(kInteract), 1U);
        EXPECT_EQ(step.Held(kInteract), !release);
        EXPECT_EQ(step.Released(kInteract), release);
        EXPECT_FALSE(step.Canceled(kInteract));
        ASSERT_EQ(step.Changes().size(), release ? 3U : 2U);
        EXPECT_EQ(step.Changes().front().Key, kOther.Key);
        EXPECT_EQ(step.Changes().subspan(1).front().Key, kInteract.Key);
        ASSERT_EQ(step.RawEvents().size(), release ? 5U : 4U);
        EXPECT_EQ(std::get<TouchEvent>(step.RawEvents().front().Payload).Phase, TouchPhase::kStart);
        EXPECT_EQ(std::get<TouchEvent>(step.RawEvents().back().Payload).Phase, TouchPhase::kCancel);
        ASSERT_TRUE(System.EndStep(Id));
        Key(PhysicalKey::kE, false);
        Key(PhysicalKey::kA, false);
        ASSERT_TRUE(System.BeginStep(Id));
        ASSERT_TRUE(System.EndStep(Id));
    }
    Touch(1, TouchPhase::kStart);
    Touch(1, TouchPhase::kCancel);
    const auto empty = System.BeginStep(Id);
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->PressCount(kInteract), 0U);
    EXPECT_TRUE(empty->Changes().empty());
    ASSERT_TRUE(System.EndStep(Id));
    Touch(1, TouchPhase::kStart);
    const auto delivered = System.BeginStep(Id);
    ASSERT_TRUE(delivered);
    Touch(1, TouchPhase::kCancel);
    EXPECT_TRUE(delivered->Held(kInteract));
    EXPECT_EQ(delivered->PressCount(kInteract), 1U);
    ASSERT_TRUE(System.EndStep(Id));
    const auto canceled = System.BeginStep(Id);
    ASSERT_TRUE(canceled);
    ASSERT_EQ(canceled->Changes().size(), 1U);
    EXPECT_EQ(canceled->Changes().front().Reason, CancelReason::kSystemCanceled);
    EXPECT_TRUE(canceled->Canceled(kInteract));
    EXPECT_FALSE(canceled->Released(kInteract));
    EXPECT_FALSE(canceled->Held(kInteract));
}

TEST_F(InputTouch, CancelDeliveredKeepsOtherSource)
{
    OpenTouch();
    Touch(1, TouchPhase::kStart);
    ASSERT_TRUE(System.BeginStep(Id));
    ASSERT_TRUE(System.EndStep(Id));
    Key(PhysicalKey::kE, true);
    Touch(1, TouchPhase::kCancel);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    EXPECT_TRUE(step->Held(kInteract));
    EXPECT_TRUE(step->Changes().empty());
    EXPECT_EQ(step->RawEvents().size(), 2U);
}

TEST_F(InputTouch, UnroutedCancelPreservesFocusLoss)
{
    OpenTouch();
    Touch(1, TouchPhase::kStart);
    ASSERT_TRUE(System.SetFocus(std::nullopt));
    Touch(1, TouchPhase::kCancel);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    ASSERT_EQ(step->RawEvents().size(), 1U);
    ASSERT_EQ(step->Changes().size(), 2U);
    EXPECT_EQ(step->Changes().front().Kind, ChangeKind::kPressed);
    EXPECT_EQ(step->Changes().back().Reason, CancelReason::kFocusLost);
}

TEST_F(InputTouch, UnroutedCancelAfterRefocusPreservesFocusLoss)
{
    OpenTouch();
    Touch(1, TouchPhase::kStart);
    ASSERT_TRUE(System.SetFocus(std::nullopt));
    ASSERT_TRUE(System.SetFocus(Id));
    ASSERT_TRUE(System.Submit({.Timestamp = {},
                               .DeviceId = 1,
                               .WindowId = {},
                               .Payload = TouchEvent{.Contact = 1, .Phase = TouchPhase::kCancel}},
                              std::nullopt));
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    ASSERT_EQ(step->RawEvents().size(), 1U);
    EXPECT_EQ(std::get<TouchEvent>(step->RawEvents().front().Payload).Phase, TouchPhase::kStart);
    ASSERT_EQ(step->Changes().size(), 2U);
    EXPECT_EQ(step->Changes().front().Kind, ChangeKind::kPressed);
    EXPECT_EQ(step->Changes().back().Kind, ChangeKind::kCanceled);
    EXPECT_EQ(step->Changes().back().Reason, CancelReason::kFocusLost);
    EXPECT_FALSE(step->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
    Touch(1, TouchPhase::kStart);
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->PressCount(kInteract), 1U);
}

TEST_F(InputTouch, WindowFocusLossClearsTouchOwnerAfterContextSwitch)
{
    OpenTouch();
    const auto previous = Id;
    Touch(1, TouchPhase::kStart);
    const auto held = System.BeginStep(previous);
    ASSERT_TRUE(held);
    EXPECT_TRUE(held->Held(kInteract));
    ASSERT_TRUE(System.EndStep(previous));

    OpenTouch();
    ASSERT_NE(Id, previous);
    ASSERT_TRUE(System.LoseWindowFocus());
    ASSERT_TRUE(System.SetFocus(Id));
    Touch(1, TouchPhase::kStart);

    const auto resumed = System.BeginStep(Id);
    ASSERT_TRUE(resumed);
    EXPECT_EQ(resumed->PressCount(kInteract), 1U);
    EXPECT_TRUE(resumed->Held(kInteract));
    ASSERT_EQ(resumed->RawEvents().size(), 1U);
    EXPECT_EQ(std::get<TouchEvent>(resumed->RawEvents().front().Payload).Phase, TouchPhase::kStart);
    ASSERT_TRUE(System.EndStep(Id));

    const auto canceled = System.BeginStep(previous);
    ASSERT_TRUE(canceled);
    ASSERT_EQ(canceled->Changes().size(), 1U);
    EXPECT_EQ(canceled->Changes().front().Reason, CancelReason::kFocusLost);
    ASSERT_TRUE(System.EndStep(previous));
}

TEST_F(InputTouch, CancelPendingPreservesOriginalMappingAndReason)
{
    constexpr MappingId kTouchLayer{.Bytes = {1}};
    constexpr MappingId kKeyLayer{.Bytes = {2}};
    constexpr MappingId kBlocker{.Bytes = {3}};
    const std::array mappings{
        MappingContext{
            .Id = kTouchLayer,
            .Bindings = {Bind(Describe(kInteract), DeviceKind::kTouch, TouchControl::kPrimary)},
        },
        MappingContext{
            .Id = kKeyLayer,
            .Bindings = {Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE)},
        },
        MappingContext{.Id = kBlocker, .Block = true, .Bindings = {}},
    };
    const std::array initial{MappingActivation{.Id = kTouchLayer}, MappingActivation{.Id = kKeyLayer}};
    const auto game = System.CreateContext(mappings, initial);
    ASSERT_TRUE(game);
    Id = *game;
    ASSERT_TRUE(System.SetFocus(Id));
    ASSERT_TRUE(System.BeginStep(Id));
    Touch(1, TouchPhase::kStart);
    Key(PhysicalKey::kE, true);
    const std::array<MappingRequest, 2> batch{
        DeactivateMapping{kTouchLayer},
        ActivateMapping{.Id = kBlocker, .Priority = 2},
    };
    ASSERT_TRUE(System.QueueMappings(Id, batch));
    ASSERT_TRUE(System.EndStep(Id));
    Touch(1, TouchPhase::kCancel);
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    ASSERT_EQ(next->Changes().size(), 2U);
    EXPECT_EQ(next->Changes().front().Kind, ChangeKind::kPressed);
    EXPECT_EQ(next->Changes().back().Kind, ChangeKind::kCanceled);
    EXPECT_EQ(next->Changes().back().Reason, CancelReason::kMappingBlocked);
    EXPECT_FALSE(next->Held(kInteract));
}
} // namespace
} // namespace pg::input::test
