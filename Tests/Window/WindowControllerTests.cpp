#include "RequestQueue.h"
#include "Result.h"
#include "Window.h"
#include "WindowController.h"
#include "WindowRequests.h"
#include "WindowTypes.h"
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <optional>
#include <thread>
#include <variant>
#include <vector>

namespace pg::app::detail
{
namespace
{
class DelayedDriver final : public WindowDriver
{
public:
    Status Apply(std::uint64_t token, const window::Control& control) override
    {
        Calls.push_back(token);
        Execution = std::this_thread::get_id();
        if (FailDispatch)
        {
            return std::unexpected(Error(kWindowSubmitDomain, 1));
        }
        if (DeferExecution && token != 0)
        {
            return {};
        }
        if (const auto* value = std::get_if<window::Capture>(&control))
        {
            Actual.Captured = value->Enabled;
        }
        if (const auto* value = std::get_if<window::RelativeMouse>(&control))
        {
            Actual.Relative = value->Enabled;
        }
        return {};
    }
    [[nodiscard]] window::Metrics Current() const noexcept override { return Actual; }
    [[nodiscard]] bool HostOwnsCapture() const noexcept override { return HostCapturing; }
    [[nodiscard]] Status CancelPendingPointer(bool capture, bool relative) override
    {
        Actual.Captured = Actual.Captured && !capture;
        Actual.Relative = Actual.Relative && !relative;
        return {};
    }
    [[nodiscard]] window::Capabilities Supported() const noexcept override
    {
        return {.Title = true, .Size = true, .Display = true, .Capture = true, .Relative = true};
    }
    [[nodiscard]] bool Captured() const { return Actual.Captured; }
    window::Metrics Actual{.Id = 1, .Focused = true};
    bool FailDispatch{};
    bool DeferExecution{};
    bool HostCapturing{};
    std::thread::id Execution;
    std::vector<std::uint64_t> Calls;
};
TEST(WindowControl, DelayedAck)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = 1});
    DelayedDriver driver;
    WindowController controller(queue, driver);
    std::optional<WindowRequest> submitted;
    std::thread::id producer;
    std::jthread(
        [&]
        {
            producer = std::this_thread::get_id();
            submitted = *endpoint.Submit(SetContentSize{.Width = 1280, .Height = 720});
        })
        .join();
    if (!submitted)
    {
        FAIL() << "工作线程没有返回票据";
    }
    const auto ticket = *submitted;
    ASSERT_TRUE(controller.Drain());
    EXPECT_NE(producer, driver.Execution);
    EXPECT_EQ(driver.Execution, std::this_thread::get_id());
    EXPECT_EQ(ticket.State(), RequestState::kPending);
    driver.Actual.Content = {.Width = 1200, .Height = 680};
    ASSERT_TRUE(controller.OnConfirmation({ticket.Id(), driver.Current(), window::Outcome::kSucceeded}));
    const auto actual = driver.Current();
    EXPECT_EQ(actual.Content.Width, 1200U);
    EXPECT_EQ(ticket.State(), RequestState::kSucceeded);
    const auto enter = *endpoint.Submit(SetDisplayMode{true});
    ASSERT_TRUE(controller.Drain());
    const auto leave = *endpoint.Submit(SetDisplayMode{false});
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(driver.Calls.back(), enter.Id());
    driver.Actual.Scale = 1.5F;
    ASSERT_TRUE(controller.OnConfirmation({enter.Id(), driver.Current(), window::Outcome::kFailed}));
    EXPECT_EQ(enter.State(), RequestState::kFailed);
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(driver.Calls.back(), leave.Id());
    ASSERT_TRUE(controller.OnConfirmation({leave.Id(), driver.Current(), window::Outcome::kSucceeded}));
    EXPECT_EQ(leave.State(), RequestState::kSucceeded);
}
TEST(WindowControl, MatchingTokenWithStaleNativeGeneration)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    DelayedDriver driver;
    const auto previous = driver.Current();
    ++driver.Actual.Id;
    queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = driver.Actual.Id});
    WindowController controller(queue, driver);
    const auto request = *endpoint.Submit(SetTitle{"New surface"});
    ASSERT_TRUE(controller.Drain());
    ASSERT_EQ(driver.Calls.back(), request.Id());
    ASSERT_EQ(request.State(), RequestState::kPending);
    ASSERT_NE(previous.Id, driver.Current().Id);
    ASSERT_TRUE(controller.OnConfirmation({request.Id(), previous, window::Outcome::kSucceeded}));
    EXPECT_EQ(request.State(), RequestState::kCanceled);
    ASSERT_TRUE(controller.OnConfirmation({request.Id(), driver.Current(), window::Outcome::kSucceeded}));
    EXPECT_EQ(request.State(), RequestState::kCanceled);

    const auto retry = *endpoint.Submit(SetTitle{"New surface"});
    ASSERT_TRUE(controller.Drain());
    ASSERT_TRUE(controller.OnConfirmation({retry.Id(), driver.Current(), window::Outcome::kSucceeded}));
    EXPECT_EQ(retry.State(), RequestState::kSucceeded);
}
TEST(WindowControl, LateReceiptDuringPendingAcquisition)
{
    for (const bool relative : {false, true})
    {
        RequestQueue queue;
        const auto endpoint = queue.Begin(true);
        queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = 1});
        DelayedDriver driver;
        WindowController controller(queue, driver);
        const WindowCommand acquire =
            relative ? WindowCommand{SetRelativeMouse{true}} : WindowCommand{SetMouseCapture{true}};
        const auto old = *endpoint.Submit(acquire);
        ASSERT_TRUE(controller.Drain());
        const auto stale = driver.Current();
        ASSERT_TRUE(controller.RevokePointer());
        ASSERT_EQ(old.State(), RequestState::kCanceled);
        driver.DeferExecution = true;
        const auto next = *endpoint.Submit(acquire);
        ASSERT_TRUE(controller.Drain());
        ASSERT_EQ(driver.Calls.back(), next.Id());
        const auto calls = driver.Calls.size();
        for (const auto outcome : {window::Outcome::kSucceeded, window::Outcome::kFailed})
        {
            ASSERT_TRUE(controller.OnConfirmation({old.Id(), stale, outcome}));
            EXPECT_EQ(driver.Calls.size(), calls);
            EXPECT_FALSE(driver.Actual.Captured || driver.Actual.Relative);
            EXPECT_EQ(next.State(), RequestState::kPending);
        }
        ASSERT_TRUE(controller.OnConfirmation({next.Id(), driver.Current(), window::Outcome::kFailed}));
        EXPECT_EQ(next.State(), RequestState::kFailed);
        EXPECT_EQ(driver.Calls.size(), calls);
        driver.DeferExecution = false;
        const auto retry = *endpoint.Submit(acquire);
        ASSERT_TRUE(controller.Drain());
        ASSERT_TRUE(controller.OnConfirmation({old.Id(), stale, window::Outcome::kFailed}));
        EXPECT_EQ(driver.Calls.back(), retry.Id());
        EXPECT_TRUE(relative ? driver.Actual.Relative : driver.Actual.Captured);
        ASSERT_TRUE(controller.OnConfirmation({retry.Id(), driver.Current(), window::Outcome::kSucceeded}));
        EXPECT_EQ(retry.State(), RequestState::kSucceeded);
    }
}
TEST(WindowControl, LateCapture)
{
    for (const bool relative : {false, true})
    {
        for (const int revoke : {0, 1, 2})
        {
            for (const bool replace : {false, true})
            {
                RequestQueue queue;
                auto endpoint = queue.Begin(true);
                WindowPolicy policy{.Active = true, .Focused = true, .SurfaceGeneration = 1};
                queue.Update(policy);
                DelayedDriver driver;
                WindowController controller(queue, driver);
                const WindowCommand acquire =
                    relative ? WindowCommand{SetRelativeMouse{true}} : WindowCommand{SetMouseCapture{true}};
                const auto old = *endpoint.Submit(acquire);
                ASSERT_TRUE(controller.Drain());
                if (revoke == 0)
                {
                    policy.Focused = false;
                    ++policy.FocusGeneration;
                }
                if (revoke == 1)
                {
                    queue.End();
                }
                if (revoke == 2)
                {
                    ++policy.SurfaceGeneration;
                    ++driver.Actual.Id;
                }
                queue.Update(policy);
                ASSERT_TRUE(controller.RevokePointer());
                EXPECT_EQ(old.State(), RequestState::kCanceled);
                if (revoke == 1)
                {
                    endpoint = queue.Begin(true);
                }
                policy.Focused = true;
                queue.Update(policy);
                if (replace)
                {
                    const auto next = *endpoint.Submit(acquire);
                    ASSERT_TRUE(controller.Drain());
                    ASSERT_TRUE(controller.OnConfirmation({next.Id(), driver.Current(), window::Outcome::kSucceeded}));
                    EXPECT_EQ(next.State(), RequestState::kSucceeded);
                }
                if (relative)
                {
                    driver.Actual.Relative = true;
                }
                else
                {
                    driver.Actual.Captured = true;
                }
                auto late = driver.Current();
                late.Id = 1;
                for (const auto outcome : {window::Outcome::kSucceeded, window::Outcome::kFailed})
                {
                    ASSERT_TRUE(controller.OnConfirmation({old.Id(), late, outcome}));
                    EXPECT_EQ(old.State(), RequestState::kCanceled);
                    EXPECT_EQ(relative ? driver.Actual.Relative : driver.Captured(), replace);
                }
            }
        }
    }
}
TEST(WindowControl, ExitConsumedOnce)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = 1});
    DelayedDriver driver;
    WindowController controller(queue, driver);
    const auto exit = *endpoint.Submit(ExitGame{});
    const auto other = *endpoint.Submit(SetTitle{"unused"});
    ASSERT_TRUE(controller.Drain());
    EXPECT_TRUE(driver.Calls.empty());
    EXPECT_EQ(exit.State(), RequestState::kPending);
    EXPECT_TRUE(controller.TakeExit());
    EXPECT_FALSE(controller.TakeExit());
    queue.End();
    EXPECT_EQ(exit.State(), RequestState::kSucceeded);
    EXPECT_EQ(other.State(), RequestState::kCanceled);
}

TEST(WindowControl, StopPreservesHostCapture)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(true);
    queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = 1});
    DelayedDriver driver;
    WindowController controller(queue, driver);
    const auto relative = endpoint.Submit(SetRelativeMouse{true});
    ASSERT_TRUE(relative);
    ASSERT_TRUE(controller.Drain());
    const auto stale = driver.Current();
    driver.HostCapturing = true;
    driver.Actual.Captured = true;
    queue.End();
    ASSERT_TRUE(controller.RevokePointer());
    EXPECT_EQ(relative->State(), RequestState::kCanceled);
    EXPECT_TRUE(driver.Actual.Captured);
    EXPECT_FALSE(driver.Actual.Relative);
    ASSERT_TRUE(controller.OnConfirmation({relative->Id(), stale, window::Outcome::kSucceeded}));
    EXPECT_TRUE(driver.Actual.Captured);
}

TEST(WindowControl, FocusAndMissingReceipt)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    queue.Update({.Active = true, .Focused = true, .SurfaceGeneration = 1});
    DelayedDriver driver;
    WindowController controller(queue, driver);
    driver.Actual.Focused = false;
    const auto capture = *endpoint.Submit(SetMouseCapture{true});
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(capture.State(), RequestState::kRejected);
    EXPECT_TRUE(driver.Calls.empty());
    driver.FailDispatch = true;
    const auto mode = *endpoint.Submit(SetDisplayMode{true});
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(mode.State(), RequestState::kFailed);
    driver.FailDispatch = false;
    const auto size = *endpoint.Submit(SetContentSize{.Width = 640, .Height = 480});
    ASSERT_TRUE(controller.Drain());
    EXPECT_EQ(driver.Calls.back(), size.Id());
    ASSERT_TRUE(controller.OnConfirmation(
        {.Token = size.Id(), .Actual = driver.Current(), .Outcome = window::Outcome::kSucceeded}));
    EXPECT_EQ(size.State(), RequestState::kSucceeded);
}
} // namespace
} // namespace pg::app::detail
