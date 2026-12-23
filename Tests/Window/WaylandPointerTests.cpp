#include "../Input/InputFixture.h"
#include "DesktopEvents.h"
#include "EditorPlatform.h"
#include "NativeView.h"
#include "RequestQueue.h"
#include "WindowController.h"
#include "WindowState.h"
#include <InputAction.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <Result.h>
#include <Window.h>
#include <WindowRequests.h>
#include <WindowTypes.h>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <linux/input-event-codes.h>
#include <variant>
#include <wayland-client-protocol.h>
#include <wayland-util.h>

namespace pg::app::detail
{
namespace
{
using namespace window::detail;
using WaylandPointer = input::test::InputFixture;

TEST_F(WaylandPointer, Coordinates)
{
    const auto binding = input::test::Bind(input::Describe(input::test::kInteract), input::DeviceKind::kMouse,
                                           input::MouseButton::kLeft);
    ASSERT_NO_FATAL_FAILURE(Open({binding}));
    const auto otherPanel = System.CreateContext({}, {});
    ASSERT_TRUE(otherPanel);
    for (const float scale : {1.0F, 1.5F, 2.0F})
    {
        DesktopEvents events;
        const auto send = [&](PointerSample sample, bool locked = true)
        {
            ASSERT_TRUE(events.OnMessage({.Pointer = sample, .Actual = {.Id = 4, .Scale = scale, .Relative = locked}}));
        };
        send(PointerRelative{{.X = 9, .Y = 9}}, false);
        send(PointerPosition{{.X = 25, .Y = 40}});
        send(PointerButton{.Code = BTN_LEFT, .Down = true});
        send(PointerRelative{{.X = 1.25F, .Y = -2.5F}});
        send(PointerScrollBegin{});
        send(PointerScroll{.Horizontal = {.Distance = 25}, .Vertical = {.Distance = 30, .Steps = 1, .Value120 = 60}});
        send(PointerPosition{{.X = 125, .Y = 40}});
        send(PointerButton{.Code = BTN_LEFT, .Down = false});

        const auto batch = events.Drain();
        ASSERT_EQ(batch.size(), 6U);
        const auto payload = [&batch](std::size_t index) -> const input::EventPayload&
        { return std::get<input::Event>(batch.at(index)).Payload; };
        EXPECT_EQ(std::get<input::MousePositionEvent>(payload(0)).Position, (input::Axis2{25, 40}));
        EXPECT_TRUE(std::get<input::MouseButtonEvent>(payload(1)).Down);
        EXPECT_EQ(std::get<input::MouseMotionEvent>(payload(2)).Delta, (input::Axis2{1.25F, -2.5F}));
        EXPECT_EQ(std::get<input::MouseWheelEvent>(payload(3)).Delta, (input::Axis2{2.5F, -0.5F}));
        EXPECT_EQ(std::get<input::MousePositionEvent>(payload(4)).Position, (input::Axis2{125, 40}));
        EXPECT_FALSE(std::get<input::MouseButtonEvent>(payload(5)).Down);

        auto panel = Id;
        for (const auto& sample : batch)
        {
            const auto& event = std::get<input::Event>(sample);
            if (const auto* move = std::get_if<input::MousePositionEvent>(&event.Payload))
            {
                constexpr float kPanelBoundary = 100;
                panel = move->Position.X < kPanelBoundary ? Id : *otherPanel;
            }
            ASSERT_TRUE(System.Submit(event, panel));
        }
        const auto original = System.BeginStep(Id);
        ASSERT_TRUE(original);
        EXPECT_TRUE(original->Pressed(input::test::kInteract));
        EXPECT_TRUE(original->Released(input::test::kInteract));
        EXPECT_FALSE(original->Canceled(input::test::kInteract));
        ASSERT_TRUE(System.EndStep(Id));
        const auto other = System.BeginStep(*otherPanel);
        ASSERT_TRUE(other);
        EXPECT_TRUE(other->RawEvents().empty());
        ASSERT_TRUE(System.EndStep(*otherPanel));
    }
}

TEST_F(WaylandPointer, ScrollOrder)
{
    DesktopEvents events;
    WindowState state;
    state.Events.Sink = &events;
    state.Events.NativeSink = &events;
    state.Events.SeatName = 1;
    state.Events.Actual.Id = 4;
    state.Pointer.EnterSerial = 1;
    const auto& callbacks = PointerCallbacks();
    // 直接调用接收回调，保留同一指针帧的原生顺序。
    callbacks.motion(&state, nullptr, 0, wl_fixed_from_int(20), wl_fixed_from_int(30));
    callbacks.axis_discrete(&state, nullptr, WL_POINTER_AXIS_VERTICAL_SCROLL, 1);
    callbacks.motion(&state, nullptr, 0, wl_fixed_from_int(120), wl_fixed_from_int(30));
    callbacks.button(&state, nullptr, 0, 0, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);

    const auto prefix = events.Drain();
    ASSERT_EQ(prefix.size(), 1U);
    EXPECT_EQ(std::get<input::MousePositionEvent>(std::get<input::Event>(prefix.front()).Payload).Position.X, 20);

    callbacks.axis_value120(&state, nullptr, WL_POINTER_AXIS_VERTICAL_SCROLL, 60);
    callbacks.frame(&state, nullptr);
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 3U);
    EXPECT_EQ(std::get<input::MouseWheelEvent>(std::get<input::Event>(batch.at(0)).Payload).Delta.Y, -0.5F);
    EXPECT_EQ(std::get<input::MousePositionEvent>(std::get<input::Event>(batch.at(1)).Payload).Position.X, 120);
    EXPECT_TRUE(std::get<input::MouseButtonEvent>(std::get<input::Event>(batch.at(2)).Payload).Down);

    callbacks.axis_discrete(&state, nullptr, WL_POINTER_AXIS_VERTICAL_SCROLL, 1);
    callbacks.axis_discrete(&state, nullptr, WL_POINTER_AXIS_VERTICAL_SCROLL, -1);
    callbacks.motion(&state, nullptr, 0, wl_fixed_from_int(130), wl_fixed_from_int(30));
    callbacks.frame(&state, nullptr);
    const auto canceled = events.Drain();
    ASSERT_EQ(canceled.size(), 1U);
    EXPECT_EQ(std::get<input::MousePositionEvent>(std::get<input::Event>(canceled.front()).Payload).Position.X, 130);
}

// 合成器夹具控制约束何时创建与回执，WindowState 处理回执和撤销。
struct PointerDriver final : WindowDriver
{
    [[nodiscard]] Status Apply(std::uint64_t token, const window::Control& control) override
    {
        if (!Protocols)
        {
            return State.ApplyPointer(token, control);
        }
        if (const auto* capture = std::get_if<window::Capture>(&control))
        {
            State.Pointer.WantCapture = capture->Enabled;
            if (State.Events.Actual.Relative)
            {
                State.Events.Actual.Captured = capture->Enabled;
            }
            else if (capture->Enabled)
            {
                State.Pointer.ConstraintId = ++LastConstraint;
            }
            else
            {
                State.RevokePointer(false);
            }
            return {};
        }
        if (std::get<window::RelativeMouse>(control).Enabled)
        {
            State.Pointer.ConstraintId = ++LastConstraint;
            State.Pointer.WantRelative = true;
            State.Pointer.RelativeToken = token;
        }
        else
        {
            State.RevokePointer(false);
        }
        return {};
    }
    [[nodiscard]] Status CancelPendingPointer(bool capture, bool relative) override
    {
        EXPECT_FALSE(capture);
        EXPECT_TRUE(relative);
        const bool preserveHostCapture = HostCapturing && State.Pointer.WantCapture;
        State.RevokePointer(false);
        if (preserveHostCapture)
        {
            State.Pointer.WantCapture = true;
            State.Pointer.ConstraintId = ++LastConstraint;
        }
        return {};
    }
    [[nodiscard]] bool HostOwnsCapture() const noexcept override { return HostCapturing; }
    [[nodiscard]] window::Metrics Current() const noexcept override { return State.Events.Actual; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {.Relative = Protocols}; }

    WindowState State;
    std::uint32_t LastConstraint{};
    bool Protocols{true};
    bool HostCapturing{};
};

TEST_F(WaylandPointer, ReleaseHostCaptureBeforeConfirmationAfterStop)
{
    DesktopEvents events;
    PointerDriver driver;
    auto& state = driver.State;
    state.Events.Sink = &events;
    state.Events.Actual = {.Id = 1, .Focused = true};
    RequestQueue queue;
    WindowController controller(queue, driver);
    const auto endpoint = queue.Begin(true);
    queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = 1});

    const auto lock = endpoint.Submit(SetRelativeMouse{true});
    ASSERT_TRUE(lock);
    ASSERT_TRUE(controller.Drain());
    state.ObservePointerConstraint(driver.LastConstraint, true);
    const auto receipts = events.Drain();
    ASSERT_EQ(receipts.size(), 1U);
    const auto& locked = std::get<window::WindowEvent>(receipts.front());
    ASSERT_TRUE(locked.Ack);
    ASSERT_TRUE(controller.OnConfirmation(locked.Ack.value_or(window::Confirmation{})));
    ASSERT_EQ(lock->State(), RequestState::kSucceeded);

    driver.HostCapturing = true;
    ASSERT_TRUE(editor::detail::UpdatePointerCapture(driver, true));
    ASSERT_TRUE(driver.Current().Captured);
    queue.End();
    ASSERT_TRUE(controller.RevokePointer());
    ASSERT_TRUE(state.Pointer.WantCapture);
    ASSERT_FALSE(driver.Current().Relative);
    ASSERT_FALSE(driver.Current().Captured);
    const auto confined = state.Pointer.ConstraintId;
    ASSERT_NE(confined, 0U);

    driver.HostCapturing = false;
    ASSERT_TRUE(editor::detail::UpdatePointerCapture(driver, false));
    EXPECT_FALSE(state.Pointer.WantCapture);
    EXPECT_EQ(state.Pointer.ConstraintId, 0U);
    state.ObservePointerConstraint(confined, true);
    EXPECT_FALSE(driver.Current().Captured);
}

TEST_F(WaylandPointer, LateLock)
{
    DesktopEvents events;
    PointerDriver driver;
    auto& state = driver.State;
    state.Events.Sink = &events;
    state.Events.Actual = {.Id = 1, .Focused = true};
    state.Events.SeatName = 10;
    RequestQueue queue;
    WindowController controller(queue, driver);
    auto endpoint = queue.Begin(true);
    WindowPolicy policy{.Active = true, .Focused = true, .SurfaceGeneration = 1};
    queue.Update(policy);

    const auto receipts = [&]
    {
        for (const auto& event : events.Drain())
        {
            const auto& message = std::get<window::WindowEvent>(event);
            if (message.Ack)
            {
                ASSERT_TRUE(controller.OnConfirmation(*message.Ack));
            }
            else if (message.Kind == window::EventKind::kCaptureLost)
            {
                ASSERT_TRUE(controller.RevokePointer());
            }
        }
    };
    const auto escape = [&]
    {
        ASSERT_TRUE(controller.RevokePointer());
        policy.Focused = false;
        queue.Update(policy);
        policy.Focused = true;
        queue.Update(policy);
    };

    constexpr SetRelativeMouse kAcquire{true};
    const auto queued = endpoint.Submit(kAcquire);
    ASSERT_TRUE(queued);
    ASSERT_NO_FATAL_FAILURE(escape());
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(queued->State(), RequestState::kRejected);
    EXPECT_EQ(driver.LastConstraint, 0U);

    const auto sent = endpoint.Submit(kAcquire);
    ASSERT_TRUE(sent);
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(sent->State(), RequestState::kPending);
    const auto oldLock = driver.LastConstraint;
    ASSERT_NO_FATAL_FAILURE(escape());
    EXPECT_EQ(sent->State(), RequestState::kCanceled);
    EXPECT_EQ(state.Pointer.ConstraintId, 0U);

    const auto fresh = endpoint.Submit(kAcquire);
    ASSERT_TRUE(fresh);
    ASSERT_TRUE(controller.Drain());
    const auto freshLock = driver.LastConstraint;
    ASSERT_NE(freshLock, oldLock);
    state.ObservePointerConstraint(oldLock, true);
    ASSERT_NO_FATAL_FAILURE(receipts());
    EXPECT_EQ(fresh->State(), RequestState::kPending);
    EXPECT_FALSE(state.Events.Actual.Relative);
    state.ObservePointerConstraint(freshLock, true);
    ASSERT_NO_FATAL_FAILURE(receipts());
    EXPECT_EQ(fresh->State(), RequestState::kSucceeded);
    state.ObservePointerConstraint(oldLock, false);
    ASSERT_NO_FATAL_FAILURE(receipts());
    EXPECT_TRUE(state.Events.Actual.Relative);

    queue.End();
    ASSERT_TRUE(controller.RevokePointer());
    EXPECT_FALSE(state.Events.Actual.Relative);
    endpoint = queue.Begin(true);
    queue.Update(policy);
    const auto reopened = endpoint.Submit(kAcquire);
    ASSERT_TRUE(reopened);
    ASSERT_TRUE(controller.Drain());
    state.ObservePointerConstraint(driver.LastConstraint, true);
    ASSERT_NO_FATAL_FAILURE(receipts());
    EXPECT_EQ(reopened->State(), RequestState::kSucceeded);
    EXPECT_TRUE(state.Events.Actual.Relative);

    state.RemoveSeat(10);
    ASSERT_NO_FATAL_FAILURE(receipts());
    EXPECT_FALSE(state.Events.Actual.Relative);
    state.ObservePointerConstraint(driver.LastConstraint, true);
    EXPECT_FALSE(state.Events.Actual.Relative);

    driver.Protocols = false;
    EXPECT_FALSE(state.PointerSupported().Relative);
    const auto unsupported = endpoint.Submit(kAcquire);
    ASSERT_TRUE(unsupported);
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(unsupported->State(), RequestState::kUnsupported);
    ASSERT_TRUE(state.ApplyPointer(999, window::RelativeMouse{true}));
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 1U);
    const auto& native = std::get<window::WindowEvent>(batch.front());
    EXPECT_EQ(native.Ack.value_or(window::Confirmation{}).Outcome, window::Outcome::kUnsupported);
}
} // namespace
} // namespace pg::app::detail
