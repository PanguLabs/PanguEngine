#include "DesktopEvents.h"
#include "NativeView.h"
#include "PointerControl.h"
#include "WindowControl.h"
#include <Carbon/Carbon.h> // IWYU pragma: keep
#include <IOKit/hidsystem/IOLLEvent.h>
#include <InputEvent.h>
#include <Window.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <variant>

namespace
{
using pg::app::detail::DesktopEvents;
using pg::input::Event;
using pg::input::KeyEvent;
using pg::input::MouseButtonEvent;
using pg::input::MouseMotionEvent;
using pg::input::MousePositionEvent;
using pg::input::MouseWheelEvent;
using pg::window::EventKind;
using pg::window::Metrics;
using pg::window::WindowEvent;
using namespace pg::window::detail;

TEST(MacInput, MixedBatch)
{
    DesktopEvents events;
    const Metrics focused{.Id = 1, .Focused = true};
    const Metrics unfocused{.Id = 1};
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E, .Character = U'é'}, .Actual = focused}));
    ASSERT_TRUE(events.OnMessage({.Sample = PointerScroll{{.X = 1.0F, .Y = -2.0F}}, .Actual = focused}));
    ASSERT_TRUE(
        events.OnWindow({.NativeGeneration = 1, .Actual = unfocused, .Kind = EventKind::kFocusLost, .Timestamp = {}}));
    ASSERT_TRUE(events.OnWindow({.NativeGeneration = 1,
                                 .Actual = unfocused,
                                 .Kind = EventKind::kConfirmation,
                                 .Timestamp = {},
                                 .Ack = pg::window::Confirmation{.Token = 5, .Actual = unfocused}}));
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 4U);
    const auto* key = std::get_if<Event>(&batch.at(0));
    ASSERT_NE(key, nullptr);
    const auto* sample = std::get_if<KeyEvent>(&key->Payload);
    ASSERT_NE(sample, nullptr);
    EXPECT_EQ(sample->Physical, pg::input::PhysicalKey::kE);
    EXPECT_EQ(sample->Logical, pg::input::LogicalKey(U'é'));
    const auto* scroll = std::get_if<Event>(&batch.at(1));
    ASSERT_NE(scroll, nullptr);
    EXPECT_TRUE(std::holds_alternative<MouseWheelEvent>(scroll->Payload));
    ASSERT_TRUE(std::holds_alternative<WindowEvent>(batch.at(2)));
    EXPECT_EQ(std::get<WindowEvent>(batch.at(2)).Kind, EventKind::kFocusLost);
    ASSERT_TRUE(std::holds_alternative<WindowEvent>(batch.at(3)));
    EXPECT_EQ(std::get<WindowEvent>(batch.at(3)).Kind, EventKind::kConfirmation);
    EXPECT_TRUE(events.Drain().empty());
}

TEST(MacInput, RetinaPointer)
{
    const auto sample = PointerMotion{
        .Position = ContentPoint({.X = 22.0F, .Y = 67.0F}, {.X = 2.0F, .Y = 3.0F}, 80.0F),
        .Delta = {.X = 3.0F, .Y = -4.0F},
    };
    for (const float scale : {1.0F, 2.0F})
    {
        DesktopEvents events;
        Metrics actual{.Id = 1, .Scale = scale, .Focused = true};
        ASSERT_TRUE(events.OnMessage({.Sample = sample, .Actual = actual}));
        actual.Relative = true;
        ASSERT_TRUE(events.OnMessage({.Sample = sample, .Actual = actual}));
        const auto batch = events.Drain();
        ASSERT_EQ(batch.size(), 2U);
        const auto* first = std::get_if<Event>(&batch.at(0));
        const auto* second = std::get_if<Event>(&batch.at(1));
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        const auto* position = std::get_if<MousePositionEvent>(&first->Payload);
        const auto* motion = std::get_if<MouseMotionEvent>(&second->Payload);
        ASSERT_NE(position, nullptr);
        ASSERT_NE(motion, nullptr);
        EXPECT_FLOAT_EQ(position->Position.X, 20.0F);
        EXPECT_FLOAT_EQ(position->Position.Y, 16.0F);
        EXPECT_FLOAT_EQ(motion->Delta.X, 3.0F);
        EXPECT_FLOAT_EQ(motion->Delta.Y, -4.0F);
    }
}

TEST(MacInput, DragOutsideThenRelease)
{
    DesktopEvents events;
    const Metrics captured{.Id = 1, .Focused = true, .Captured = true};
    ASSERT_TRUE(events.OnMessage({.Sample = PointerButton{.Down = true}, .Actual = captured}));
    ASSERT_TRUE(events.OnMessage(
        {.Sample = PointerMotion{.Position = {.X = -5.0F, .Y = 210.0F}, .Delta = {}}, .Actual = captured}));
    ASSERT_TRUE(events.OnMessage({.Sample = PointerButton{}, .Actual = captured}));
    ASSERT_TRUE(events.OnMessage({.Sample = PointerButton{}, .Actual = captured}));
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 3U);
    ASSERT_TRUE(std::holds_alternative<Event>(batch.at(1)));
    const auto* motion = std::get_if<MousePositionEvent>(&std::get<Event>(batch.at(1)).Payload);
    ASSERT_NE(motion, nullptr);
    EXPECT_FLOAT_EQ(motion->Position.X, -5.0F);
    EXPECT_FLOAT_EQ(motion->Position.Y, 210.0F);
    ASSERT_TRUE(std::holds_alternative<Event>(batch.at(2)));
    const auto* release = std::get_if<MouseButtonEvent>(&std::get<Event>(batch.at(2)).Payload);
    ASSERT_NE(release, nullptr);
    EXPECT_EQ(release->Button, pg::input::MouseButton::kLeft);
    EXPECT_FALSE(release->Down);
}

TEST(MacInput, CaptureFailureAndRepeatedRelease)
{
    Metrics actual{.Id = 1};
    EXPECT_FALSE(SetLocalCapture(actual, true, true));
    actual.Focused = true;
    EXPECT_FALSE(SetLocalCapture(actual, true, false));
    EXPECT_FALSE(actual.Captured);
    EXPECT_TRUE(SetLocalCapture(actual, true, true));
    EXPECT_TRUE(actual.Captured);
    EXPECT_TRUE(SetLocalCapture(actual, false, false));
    EXPECT_TRUE(SetLocalCapture(actual, false, false));
    EXPECT_FALSE(actual.Captured);

    int attempts{};
    bool allowed{};
    bool connected{true};
    const auto associate = [&](bool next)
    {
        ++attempts;
        if (allowed)
        {
            connected = next;
        }
        return allowed;
    };
    EXPECT_FALSE(SetRelativeMode(actual, true, true, associate));
    EXPECT_FALSE(actual.Relative);
    EXPECT_TRUE(connected);
    allowed = true;
    EXPECT_TRUE(SetRelativeMode(actual, true, true, associate));
    EXPECT_TRUE(actual.Relative);
    EXPECT_FALSE(connected);
    allowed = false;
    EXPECT_FALSE(SetRelativeMode(actual, false, false, associate));
    EXPECT_TRUE(actual.Relative);
    EXPECT_FALSE(connected);
    allowed = true;
    EXPECT_TRUE(SetRelativeMode(actual, false, false, associate));
    EXPECT_TRUE(SetRelativeMode(actual, false, false, associate));
    EXPECT_FALSE(actual.Relative);
    EXPECT_TRUE(connected);
    EXPECT_EQ(attempts, 4);
}

TEST(MacInput, DeferredReleasePublishesCaptureLostOnce)
{
    DesktopEvents events;
    WindowControl window;
    window.Sink = &events;
    window.Actual = {.Id = 1, .Focused = true, .Captured = true, .Relative = true};
    PendingPointerRelease pending;
    bool cursorVisible{};
    int attempts{};
    int reset{};
    const auto associate = [&](bool connected)
    {
        EXPECT_TRUE(connected);
        return ++attempts > 1;
    };
    const auto onRelease = [&](bool lost) { reset += static_cast<int>(lost); };

    pending.Request(PointerReleaseScope::kAll);
    EXPECT_FALSE(pending.Try(window, cursorVisible, associate, onRelease));
    EXPECT_TRUE(window.Actual.Relative);
    EXPECT_TRUE(window.Actual.Captured);
    EXPECT_FALSE(cursorVisible);
    EXPECT_TRUE(events.Drain().empty());

    // Stop 在待恢复期间撤销相对模式，完整释放及通知责任继续保留。
    pending.Request(PointerReleaseScope::kRelative);
    EXPECT_TRUE(pending.Try(window, cursorVisible, associate, onRelease));
    EXPECT_TRUE(pending.Try(window, cursorVisible, associate, onRelease));
    EXPECT_EQ(attempts, 2);
    EXPECT_EQ(reset, 1);
    EXPECT_TRUE(cursorVisible);
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 1U);
    const auto* lost = std::get_if<WindowEvent>(&batch.front());
    ASSERT_NE(lost, nullptr);
    EXPECT_EQ(lost->Kind, EventKind::kCaptureLost);
    EXPECT_FALSE(lost->Actual.Relative);
    EXPECT_FALSE(lost->Actual.Captured);
}

TEST(MacInput, DeferredRelativeReleasePreservesHostDrag)
{
    DesktopEvents events;
    WindowControl window;
    window.Sink = &events;
    window.Actual = {.Id = 1, .Focused = true, .Captured = true, .Relative = true};
    PendingPointerRelease pending;
    ContentDrag drag;
    ASSERT_TRUE(drag.Accept(PointerPhase::kDown, 0, true));
    bool cursorVisible{};
    int attempts{};
    const auto associate = [&](bool connected)
    {
        EXPECT_TRUE(connected);
        return ++attempts > 1;
    };
    const auto onRelease = [&](bool lost)
    {
        if (lost)
        {
            drag.Reset();
        }
    };

    pending.Request(PointerReleaseScope::kRelative);
    EXPECT_FALSE(pending.Try(window, cursorVisible, associate, onRelease));
    EXPECT_TRUE(pending.Try(window, cursorVisible, associate, onRelease));
    EXPECT_TRUE(window.Actual.Captured);
    EXPECT_FALSE(window.Actual.Relative);
    EXPECT_TRUE(drag.Continues(PointerPhase::kDrag, 0));
    EXPECT_TRUE(drag.Accept(PointerPhase::kUp, 0, false));
    EXPECT_TRUE(events.Drain().empty());
}

TEST(MacInput, TicketedRelativeFailureDoesNotScheduleRelease)
{
    DesktopEvents events;
    WindowControl window;
    window.Sink = &events;
    window.Actual = {.Id = 1, .Focused = true, .Captured = true, .Relative = true};
    PendingPointerRelease pending;
    bool cursorVisible{};
    int attempts{};
    const auto associate = [&](bool connected)
    {
        EXPECT_TRUE(connected);
        return ++attempts > 1;
    };
    int releases{};
    const auto onRelease = [&](bool lost)
    {
        EXPECT_FALSE(lost);
        ++releases;
    };

    EXPECT_FALSE(pending.ReleaseRelativeNow(window, cursorVisible, associate, onRelease));
    EXPECT_FALSE(pending.Scope);
    EXPECT_TRUE(window.Actual.Captured);
    EXPECT_TRUE(window.Actual.Relative);
    EXPECT_FALSE(cursorVisible);
    EXPECT_TRUE(pending.Try(window, cursorVisible, associate, onRelease));
    EXPECT_EQ(attempts, 1);
    EXPECT_EQ(releases, 0);
    EXPECT_TRUE(events.Drain().empty());

    EXPECT_TRUE(pending.ReleaseRelativeNow(window, cursorVisible, associate, onRelease));
    EXPECT_TRUE(window.Actual.Captured);
    EXPECT_FALSE(window.Actual.Relative);
    EXPECT_TRUE(cursorVisible);
    EXPECT_EQ(attempts, 2);
    EXPECT_EQ(releases, 1);
}

TEST(MacInput, ClosedPointerRecoverySurvivesRetryBudget)
{
    DetachedPointerRecovery recovery;
    int attempts{};
    int pauses{};
    const auto associate = [&](bool connected)
    {
        EXPECT_TRUE(connected);
        return ++attempts > kClosePointerAttempts + 1;
    };
    const auto restore = [&] { return recovery.Try(associate); };
    const auto pause = [&] { ++pauses; };

    EXPECT_TRUE(restore());
    EXPECT_EQ(attempts, 0);
    recovery.Take();
    EXPECT_FALSE(RetryPointerWithinBudget(restore, pause));
    EXPECT_EQ(attempts, kClosePointerAttempts);
    EXPECT_EQ(pauses, kClosePointerAttempts - 1);
    EXPECT_TRUE(recovery.NeedsRecovery());
    EXPECT_TRUE(RetryPointerWithinBudget(restore, pause));
    EXPECT_EQ(attempts, kClosePointerAttempts + 2);
    EXPECT_EQ(pauses, kClosePointerAttempts);
    EXPECT_FALSE(recovery.NeedsRecovery());
    EXPECT_TRUE(restore());
    EXPECT_EQ(attempts, kClosePointerAttempts + 2);
}

TEST(MacInput, NonContentPressDoesNotStartCapturedDrag)
{
    using enum PointerPhase;
    ContentDrag drag;
    EXPECT_FALSE(drag.Accept(kDown, 0, false));
    EXPECT_FALSE(drag.Continues(kDrag, 0));
    EXPECT_FALSE(drag.Accept(kDrag, 0, true));
    EXPECT_FALSE(drag.Accept(kUp, 0, true));

    EXPECT_TRUE(drag.Accept(kDown, 0, true));
    EXPECT_FALSE(drag.Continues(kDown, 0));
    EXPECT_FALSE(drag.Accept(kDrag, 1, false));
    EXPECT_TRUE(drag.Continues(kDrag, 0));
    EXPECT_TRUE(drag.Accept(kDrag, 0, false));
    EXPECT_TRUE(drag.Accept(kUp, 0, false));
    EXPECT_FALSE(drag.Continues(kUp, 0));
}

TEST(MacInput, DropsLateKeyAfterFocusLoss)
{
    DesktopEvents events;
    const Metrics focused{.Id = 1, .Focused = true};
    const Metrics unfocused{.Id = 1};
    const KeySample e{.Code = kVK_ANSI_E};
    ASSERT_TRUE(events.OnMessage({.Sample = e, .Actual = focused}));
    ASSERT_TRUE(
        events.OnWindow({.NativeGeneration = 1, .Actual = unfocused, .Kind = EventKind::kFocusLost, .Timestamp = {}}));
    // 即使迟到样本仍保留失焦前的焦点快照，也不能回到旧会话。
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_A}, .Actual = focused}));
    ASSERT_EQ(events.Drain().size(), 2U);
    ASSERT_TRUE(
        events.OnWindow({.NativeGeneration = 1, .Actual = focused, .Kind = EventKind::kFocusGained, .Timestamp = {}}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E, .Repeat = true}, .Actual = focused}));
    ASSERT_TRUE(
        events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E, .Action = KeyAction::kUp}, .Actual = focused}));
    ASSERT_EQ(events.Drain().size(), 1U);
    ASSERT_TRUE(events.OnMessage({.Sample = e, .Actual = focused}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E, .Repeat = true}, .Actual = focused}));
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 2U);
    ASSERT_TRUE(std::holds_alternative<Event>(batch.at(1)));
    const auto* repeat = std::get_if<KeyEvent>(&std::get<Event>(batch.at(1)).Payload);
    ASSERT_NE(repeat, nullptr);
    EXPECT_TRUE(repeat->Repeat);
}

TEST(MacInput, SideModifiersAndKeypad)
{
    DesktopEvents events;
    const Metrics focused{.Id = 1, .Focused = true};
    const auto modifier = [&](std::uint16_t code, std::uint64_t flags)
    {
        return events.OnMessage({
            .Sample = KeySample{.Code = code, .Action = KeyAction::kModifiers, .Modifiers = flags},
            .Actual = focused,
        });
    };
    constexpr std::uint64_t kLeftFlags = NX_SHIFTMASK | NX_DEVICELSHIFTKEYMASK;
    constexpr std::uint64_t kRightFlags = NX_SHIFTMASK | NX_DEVICERSHIFTKEYMASK;
    ASSERT_TRUE(modifier(kVK_Shift, kLeftFlags));
    ASSERT_TRUE(modifier(kVK_RightShift, kLeftFlags | kRightFlags));
    ASSERT_TRUE(modifier(kVK_Shift, kRightFlags));
    ASSERT_TRUE(
        events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_Keypad1, .Character = U'1'}, .Actual = focused}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_1, .Character = U'1'}, .Actual = focused}));
    const auto batch = events.Drain();
    using enum pg::input::PhysicalKey;
    constexpr std::array kPhysical{kLeftShift, kRightShift, kLeftShift, kKeypad1, kDigit1};
    ASSERT_EQ(batch.size(), kPhysical.size());
    for (std::size_t index = 0; index < batch.size(); ++index)
    {
        ASSERT_TRUE(std::holds_alternative<Event>(batch.at(index)));
        const auto* key = std::get_if<KeyEvent>(&std::get<Event>(batch.at(index)).Payload);
        ASSERT_NE(key, nullptr);
        EXPECT_EQ(key->Physical, kPhysical.at(index));
        EXPECT_EQ(key->Down, index != 2);
    }
}
} // namespace
