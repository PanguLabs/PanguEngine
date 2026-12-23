#include "../Input/InputFixture.h"
#include "DesktopInputFixture.h"
#include <GameEntry.h>
#include <InputAction.h>
#include <InputAssets.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <PanguApplication.h>
#include <Result.h>
#include <Window.h>
#include <WindowRequests.h>
#include <gtest/gtest.h>
#include <memory>
#include <optional>

namespace pg::input::test
{
namespace
{
TEST_F(DesktopInput, UnattachedStopPreservesEditorFocus)
{
    Game.FinishStop();
    ASSERT_TRUE(Desktop.Focus(Editor));
    ASSERT_TRUE(Game.Start(Host, Desktop.System(), MappingBundle{}, true));
    Game.BeginStop();
    ASSERT_TRUE(Game.StopStatus());
    Game.FinishStop();
    ASSERT_TRUE(Desktop.Dispatch(
        Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = TextCommitEvent{"editor"}}, Editor));
    const auto editor = Desktop.System().BeginStep(Editor);
    ASSERT_TRUE(editor);
    EXPECT_EQ(editor->RawEvents().size(), 1U);
    ASSERT_TRUE(Desktop.System().EndStep(Editor));
}
TEST_F(DesktopInput, EditorBeforeFirstPlayFiltersOtherWindows)
{
    app::detail::DesktopInput desktop;
    const auto editor = desktop.OpenEditor(1);
    ASSERT_TRUE(editor);
    ASSERT_TRUE(desktop.Focus(*editor));
    ASSERT_TRUE(desktop.Dispatch(
        Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 99, .Payload = TextCommitEvent{"wrong"}}, *editor));
    for (const auto kind : {window::EventKind::kFocusLost, window::EventKind::kMinimized})
    {
        ASSERT_TRUE(desktop.Dispatch(
            window::WindowEvent{.NativeGeneration = 99, .Actual = {.Id = 99}, .Kind = kind, .Timestamp = {}}, *editor));
    }
    EXPECT_TRUE(desktop.CanAdvance());
    ASSERT_TRUE(desktop.Dispatch(
        Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = TextCommitEvent{"editor"}}, *editor));
    const auto step = desktop.System().BeginStep(*editor);
    ASSERT_TRUE(step);
    ASSERT_EQ(step->RawEvents().size(), 1U);
    EXPECT_EQ(step->RawEvents().front().Sequence, 2U);
    ASSERT_TRUE(desktop.System().EndStep(*editor));
}
TEST_F(DesktopInput, EditorDragSurvivesGameReleaseLateConfirmationAndStop)
{
    const auto old = Game.Requests().Submit(app::SetMouseCapture{true});
    ASSERT_TRUE(old);
    ASSERT_TRUE(Desktop.Controller()->Drain());
    const auto captured = Native.Actual;
    ASSERT_TRUE(captured.Captured);
    ASSERT_TRUE(Desktop.Focus(Editor));
    ASSERT_FALSE(Native.Actual.Captured);
    ASSERT_EQ(old->State(), app::RequestState::kCanceled);

    Native.EditorDragging = true;
    Native.Actual.Captured = true;
    const auto release = Game.Requests().Submit(app::SetMouseCapture{false});
    ASSERT_TRUE(release);
    ASSERT_TRUE(Desktop.Controller()->Drain());
    EXPECT_EQ(release->State(), app::RequestState::kSucceeded);
    EXPECT_TRUE(Native.Actual.Captured);
    ASSERT_TRUE(Desktop.Controller()->OnConfirmation({old->Id(), captured, window::Outcome::kSucceeded}));
    EXPECT_EQ(old->State(), app::RequestState::kCanceled);
    EXPECT_TRUE(Native.Actual.Captured);
    Game.BeginStop();
    EXPECT_TRUE(Game.StopStatus());
    EXPECT_TRUE(Native.Actual.Captured);
}

TEST_F(DesktopInput, FreshPressAfterReleaseOutsideWindow)
{
    const KeyEvent key{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true};
    const MouseButtonEvent button{.Down = true};
    Send(key);
    Send(button, 2);
    auto& system = Desktop.System();
    ASSERT_TRUE(system.BeginStep(Id));
    ASSERT_TRUE(system.EndStep(Id));
    Window(window::EventKind::kFocusLost);
    Window(window::EventKind::kFocusGained);
    ASSERT_TRUE(Desktop.Dispatch(
        Event{.Timestamp = {},
              .DeviceId = 1,
              .WindowId = 1,
              .Payload = KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true, .Repeat = true}},
        std::nullopt));
    Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true, .Repeat = true});
    const auto canceled = system.BeginStep(Id);
    ASSERT_TRUE(canceled);
    EXPECT_FALSE(canceled->Held(kInteract));
    EXPECT_FALSE(canceled->Held(kPointer));
    ASSERT_EQ(canceled->RawEvents().size(), 1U);
    EXPECT_TRUE(std::get<KeyEvent>(canceled->RawEvents().front().Payload).Repeat);
    ASSERT_TRUE(system.EndStep(Id));
    Send(key);
    Send(button, 2);
    const auto pressed = system.BeginStep(Id);
    ASSERT_TRUE(pressed);
    EXPECT_EQ(pressed->PressCount(kInteract), 1U);
    EXPECT_EQ(pressed->PressCount(kPointer), 1U);
    EXPECT_EQ(pressed->RawEvents().size(), 2U);
    ASSERT_TRUE(system.EndStep(Id));
}

TEST_F(DesktopInput, FocusThenSuspend)
{
    Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true});
    Send(MouseButtonEvent{.Down = true}, 2);
    auto& system = Desktop.System();
    const auto held = system.BeginStep(Id);
    ASSERT_TRUE(held);
    EXPECT_TRUE(held->Held(kPointer));
    EXPECT_TRUE(held->Held(kInteract));
    ASSERT_TRUE(system.EndStep(Id));
    Window(window::EventKind::kCaptureLost);
    Window(window::EventKind::kFocusLost);
    ASSERT_TRUE(Desktop.Focus(Editor));
    ASSERT_TRUE(Desktop.Dispatch(Event{.Timestamp = {},
                                       .DeviceId = 1,
                                       .WindowId = 1,
                                       .Payload = KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true}},
                                 Editor));
    Window(window::EventKind::kMinimized);
    Send(DeviceDisconnectedEvent{}, 3);
    Send(
        DeviceConnectedEvent{
            .Sample = {.Kind = DeviceKind::kGamepad, .Name = "pad", .Controls = {GamepadButtonEvent{.Down = true}}},
        },
        3);
    Send(MouseMotionEvent{{.X = 4.F}}, 2);
    ASSERT_TRUE(Desktop.EndEditorFrame());
    Window(window::EventKind::kRestored);
    ASSERT_TRUE(Desktop.Focus(Id));
    const auto resumed = system.BeginStep(Id);
    ASSERT_TRUE(resumed);
    const auto step = *resumed;
    ASSERT_EQ(step.Changes().size(), 2U);
    EXPECT_EQ(step.Changes().front().Reason, CancelReason::kCaptureLost);
    EXPECT_EQ(step.Changes().back().Reason, CancelReason::kFocusLost);
    EXPECT_TRUE(step.RawEvents().empty());
    EXPECT_EQ(step.Value(kLook), Axis2{});
    ASSERT_TRUE(system.EndStep(Id));
    const auto next = system.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Changes().empty());
    EXPECT_TRUE(next->RawEvents().empty());
    ASSERT_TRUE(system.EndStep(Id));
}
TEST_F(DesktopInput, OnlyDeliverCurrentWindowOnce)
{
    ASSERT_TRUE(Desktop.Dispatch(
        Event{.Timestamp = {}, .DeviceId = 2, .WindowId = 99, .Payload = MouseMotionEvent{{.X = 8.F}}}, Id));
    Send(MouseMotionEvent{{.X = 2.F}}, 2);
    const auto step = Desktop.System().BeginStep(Id);
    ASSERT_TRUE(step);
    ASSERT_EQ(step->RawEvents().size(), 1U);
    EXPECT_EQ(step->RawEvents().front().Sequence, 2U);
    EXPECT_EQ(step->Value(kLook).X, 2.F);
    ASSERT_TRUE(Desktop.System().EndStep(Id));
}
TEST_F(DesktopInput, EditorAndRenderFramesDrainIndependently)
{
    struct RenderGame
    {
        static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
        static Result<app::LoopControl> Frame(app::GraphicsContext& /*graphics*/) noexcept
        {
            return app::LoopControl::kContinue;
        }
        void Stop() noexcept {}
    };
    app::GameEntry entry(std::make_unique<RenderGame>());
    Send(MouseMotionEvent{{.X = 2.F}}, 2);
    ASSERT_TRUE(Desktop.Focus(Editor));
    ASSERT_TRUE(Desktop.Dispatch(
        Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = TextCommitEvent{"test"}}, Editor));
    ASSERT_TRUE(Desktop.EndEditorFrame());
    auto& system = Desktop.System();
    const auto editor = system.BeginStep(Editor);
    ASSERT_TRUE(editor);
    EXPECT_TRUE(editor->RawEvents().empty());
    ASSERT_TRUE(system.EndStep(Editor));
    const auto running = entry.AdvanceInput(0.01, system, Id, Game.Requests());
    ASSERT_TRUE(running);
    EXPECT_TRUE(*running);
    const auto game = system.BeginStep(Id);
    ASSERT_TRUE(game);
    EXPECT_TRUE(game->RawEvents().empty());
    EXPECT_EQ(game->Value(kLook), Axis2{});
    ASSERT_TRUE(system.EndStep(Id));
}
TEST_F(DesktopInput, FailedStartPublishesNothing)
{
    Game.FinishStop();
    const MappingBundle invalid{
        .Mappings =
            {
                {
                    .Id = {.Bytes = {1}},
                    .Bindings = {Bind(Describe(kYaw), DeviceKind::kKeyboard, PhysicalKey::kE)},
                },
            },
        .InitialMappings = {},
    };
    EXPECT_FALSE(Game.Start(Host, Desktop.System(), invalid, true));
    EXPECT_EQ(Game.Context(), 0U);
    EXPECT_FALSE(Game.Requests().Submit(app::ExitGame{}));
}
TEST_F(DesktopInput, OrdinaryFocusLoss)
{
    Send(MouseMotionEvent{{.X = 3.F}}, 2);
    const auto ticket = Game.Requests().Submit(app::SetMouseCapture{true});
    ASSERT_TRUE(ticket);
    Window(window::EventKind::kFocusLost);
    Window(window::EventKind::kFocusGained);
    EXPECT_TRUE(Desktop.CanAdvance());
    ASSERT_TRUE(Desktop.Controller()->Drain());
    EXPECT_EQ(ticket->State(), app::RequestState::kRejected);
    const auto step = Desktop.System().BeginStep(Id);
    ASSERT_TRUE(step);
    EXPECT_EQ(step->RawEvents().size(), 1U);
    EXPECT_EQ(step->Value(kLook).X, 3.F);
    ASSERT_TRUE(Desktop.System().EndStep(Id));
}
TEST_F(DesktopInput, PauseReasons)
{
    Window(window::EventKind::kMinimized);
    ASSERT_TRUE(Desktop.Suspend(PauseReason::kCloseConfirmation, true));
    ASSERT_TRUE(Desktop.Suspend(PauseReason::kCloseConfirmation, false));
    const bool canAdvance = Desktop.CanAdvance();
    EXPECT_FALSE(canAdvance);
    EXPECT_FALSE(Desktop.TakeClockReset());
    Window(window::EventKind::kRestored);
    EXPECT_TRUE(Desktop.CanAdvance());
    EXPECT_TRUE(Desktop.TakeClockReset());
    EXPECT_FALSE(Desktop.TakeClockReset());
}
TEST_F(DesktopInput, StopBeforeWorldRetirement)
{
    Native.Actual.Captured = true;
    auto const old = Game.Requests();
    Game.BeginStop();
    EXPECT_FALSE(Native.Actual.Captured);
    EXPECT_EQ(Game.Context(), Id);
    EXPECT_FALSE(Game.Start(Host, Desktop.System(), {}, true));
    const auto rejected = old.Submit(app::ExitGame{});
    ASSERT_TRUE(rejected);
    EXPECT_EQ(rejected->State(), app::RequestState::kCanceled);
    ASSERT_TRUE(Desktop.System().BeginStep(Id));
    ASSERT_TRUE(Desktop.System().EndStep(Id));
    Game.FinishStop();
    EXPECT_EQ(Game.Context(), 0U);
    EXPECT_FALSE(Desktop.System().BeginStep(Id));
}
} // namespace
} // namespace pg::input::test
