#include "RequestQueue.h"
#include <WindowRequests.h>
#include <barrier>
#include <gtest/gtest.h>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace pg::app
{
namespace
{
using detail::RequestQueue;
using detail::WindowPolicy;

TEST(WindowRequests, WorkerAndMerge)
{
    EXPECT_FALSE(WindowRequests{}.Submit(ExitGame{}));
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    queue.Update(WindowPolicy{.Active = true});
    std::vector<WindowRequest> tickets;
    std::barrier submitted(2);
    const std::jthread worker(
        [endpoint, &tickets, &submitted]
        {
            for (auto command : std::vector<WindowCommand>{SetTitle{"A"}, SetTitle{"B"}, ExitGame{}})
            {
                auto result = endpoint.Submit(std::move(command));
                if (result)
                {
                    tickets.push_back(*result);
                }
            }
            submitted.arrive_and_wait();
        });
    submitted.arrive_and_wait();
    ASSERT_EQ(tickets.size(), 3U);
    const auto& a = tickets.front();
    const auto& b = tickets.at(1);
    EXPECT_NE(a.Id(), 0U);
    EXPECT_NE(a.Id(), b.Id());
    EXPECT_EQ(a.State(), RequestState::kCanceled);
    EXPECT_FALSE(a.Diagnostic().empty());
    const auto ready = queue.TakeReady();
    ASSERT_EQ(ready.size(), 2U);
    EXPECT_EQ(ready.front().Id, b.Id());
    const auto* title = std::get_if<SetTitle>(&ready.front().Command);
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->Title, "B");
    EXPECT_EQ(ready.back().Id, tickets.back().Id());
    const auto next = endpoint.Submit(SetTitle{"C"});
    ASSERT_TRUE(next);
    EXPECT_EQ(b.State(), RequestState::kPending);
    queue.Finish(b.Id(), RequestState::kSucceeded, "B");
    queue.End();
    EXPECT_EQ(next->State(), RequestState::kCanceled);
    EXPECT_EQ(tickets.back().State(), RequestState::kCanceled);
    const auto replacement = queue.Begin(false);
    queue.Update(WindowPolicy{.Active = true});
    EXPECT_EQ(endpoint.Submit(ExitGame{})->State(), RequestState::kCanceled);
    EXPECT_TRUE(queue.TakeReady().empty());
    EXPECT_GT(replacement.Submit(ExitGame{})->Id(), next->Id());
    queue.Finish(b.Id(), RequestState::kFailed, "late");
    EXPECT_EQ(b.State(), RequestState::kSucceeded);
    EXPECT_EQ(b.Diagnostic(), "B");
}

TEST(WindowRequests, FocusEpoch)
{
    RequestQueue queue;
    const auto pie = queue.Begin(true);
    WindowPolicy policy{.Active = true, .Focused = true};
    queue.Update(policy);
    EXPECT_EQ(pie.Submit(SetTitle{"PIE"})->State(), RequestState::kRejected);
    EXPECT_EQ(pie.Submit(SetContentSize{800, 600})->State(), RequestState::kRejected);
    EXPECT_EQ(pie.Submit(SetDisplayMode{true})->State(), RequestState::kRejected);
    const auto capture = *pie.Submit(SetMouseCapture{true});
    auto batch = queue.TakeReady();
    ASSERT_EQ(batch.size(), 1U);
    policy.Focused = false;
    ++policy.FocusGeneration;
    queue.Update(policy);
    EXPECT_EQ(pie.Submit(SetRelativeMouse{true})->State(), RequestState::kRejected);
    const auto release = *pie.Submit(SetMouseCapture{false});
    policy.Focused = true;
    ++policy.FocusGeneration;
    queue.Update(policy);
    unsigned int nativeCalls{};
    if (queue.CanExecute(batch.front()))
    {
        ++nativeCalls;
    }
    EXPECT_EQ(capture.State(), RequestState::kRejected);
    EXPECT_EQ(nativeCalls, 0U);
    batch = queue.TakeReady();
    ASSERT_EQ(batch.size(), 1U);
    EXPECT_TRUE(queue.CanExecute(batch.front()));
    queue.End();
    const auto game = queue.Begin(false);
    queue.Update(policy);
    EXPECT_EQ(release.State(), RequestState::kCanceled);
    EXPECT_FALSE(queue.CanExecute(batch.front()));
    policy.Focused = false;
    queue.Update(policy);
    EXPECT_EQ(game.Submit(SetMouseCapture{true})->State(), RequestState::kRejected);
}

TEST(WindowRequests, SwitchBarrier)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    WindowPolicy policy{.Active = true};
    queue.Update(policy);
    const SetContentSize size{.Width = 640, .Height = 480};
    const auto enter = *endpoint.Submit(SetDisplayMode{true});
    EXPECT_EQ(endpoint.Submit(size)->State(), RequestState::kRejected);
    queue.Update(policy);
    EXPECT_EQ(endpoint.Submit(size)->State(), RequestState::kRejected);
    ASSERT_EQ(queue.TakeReady().size(), 1U);
    policy.Windowed = false;
    queue.Update(policy);
    queue.Finish(enter.Id(), RequestState::kSucceeded, {});
    EXPECT_EQ(endpoint.Submit(size)->State(), RequestState::kRejected);
    const auto leave = *endpoint.Submit(SetDisplayMode{false});
    const auto resizeDuringReturn = *endpoint.Submit(size);
    EXPECT_EQ(resizeDuringReturn.State(), RequestState::kRejected);
    ASSERT_EQ(queue.TakeReady().size(), 1U);
    policy.Windowed = true;
    queue.Update(policy);
    queue.Finish(leave.Id(), RequestState::kSucceeded, {});
    const auto valid = *endpoint.Submit(size);
    EXPECT_EQ(endpoint.Submit(SetContentSize{0, 480})->State(), RequestState::kRejected);
    ASSERT_EQ(queue.TakeReady().size(), 1U);
    EXPECT_EQ(valid.State(), RequestState::kPending);
    policy.Resizable = false;
    queue.Update(policy);
    EXPECT_EQ(endpoint.Submit(size)->State(), RequestState::kUnsupported);
}

TEST(WindowRequests, RevalidateBeforeMergeAndDispatch)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    WindowPolicy policy{.Active = true, .Focused = true};
    queue.Update(policy);
    const auto capture = *endpoint.Submit(SetMouseCapture{true});
    policy.Focused = false;
    queue.Update(policy);
    policy.Focused = true;
    queue.Update(policy);
    const auto replacement = *endpoint.Submit(SetMouseCapture{true});
    EXPECT_EQ(capture.State(), RequestState::kRejected);
    const auto exit = *endpoint.Submit(ExitGame{});
    const auto batch = queue.TakeReady();
    ASSERT_EQ(batch.size(), 2U);
    ++policy.SurfaceGeneration;
    queue.Update(policy);
    EXPECT_FALSE(queue.CanExecute(batch.front()));
    EXPECT_EQ(replacement.State(), RequestState::kCanceled);
    EXPECT_TRUE(queue.CanExecute(batch.back()));
    EXPECT_EQ(exit.State(), RequestState::kPending);
    const auto title = *endpoint.Submit(SetTitle{"game"});
    EXPECT_EQ(endpoint.Submit(SetTitle{std::string("a\0b", 3)})->State(), RequestState::kRejected);
    EXPECT_EQ(title.State(), RequestState::kPending);
    policy.Active = false;
    queue.Update(policy);
    policy.Active = true;
    queue.Update(policy);
    EXPECT_EQ(exit.State(), RequestState::kCanceled);
    EXPECT_EQ(title.State(), RequestState::kCanceled);
    EXPECT_EQ(endpoint.Submit(ExitGame{})->State(), RequestState::kCanceled);
}
TEST(WindowRequests, NewSurfaceDropsOldModeBarrier)
{
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    WindowPolicy policy{.Active = true, .SurfaceGeneration = 1};
    queue.Update(policy);
    for (const bool takeOldMode : {false, true})
    {
        const auto mode = *endpoint.Submit(SetDisplayMode{true});
        if (takeOldMode)
        {
            ASSERT_EQ(queue.TakeReady().size(), 1U);
        }
        ++policy.SurfaceGeneration;
        queue.Update(policy);
        const auto size = *endpoint.Submit(SetContentSize{.Width = 640, .Height = 480});
        EXPECT_EQ(mode.State(), RequestState::kCanceled);
        ASSERT_EQ(size.State(), RequestState::kPending);
        const auto batch = queue.TakeReady();
        ASSERT_EQ(batch.size(), 1U);
        EXPECT_EQ(batch.front().Id, size.Id());
        EXPECT_TRUE(queue.CanExecute(batch.front()));
        queue.Finish(mode.Id(), RequestState::kSucceeded, "late");
        EXPECT_EQ(mode.State(), RequestState::kCanceled);
        queue.Finish(size.Id(), RequestState::kSucceeded, {});
    }
}

TEST(WindowRequests, NewSessionRequiresNewEndpoint)
{
    RequestQueue queue;
    const auto first = queue.Begin(false);
    WindowPolicy policy{.Active = true};
    queue.Update(policy);
    const auto oldExit = *first.Submit(ExitGame{});
    const auto batch = queue.TakeReady();
    ASSERT_EQ(batch.size(), 1U);
    const auto original = batch.front().Policy.SessionGeneration;
    policy.SessionGeneration = original + 8;
    queue.Update(policy);
    EXPECT_EQ(oldExit.State(), RequestState::kCanceled);
    EXPECT_FALSE(queue.CanExecute(batch.front()));
    EXPECT_EQ(first.Submit(ExitGame{})->State(), RequestState::kCanceled);
    EXPECT_TRUE(queue.TakeReady().empty());
    const auto second = queue.Begin(false);
    queue.Update(policy);
    EXPECT_EQ(first.Submit(ExitGame{})->State(), RequestState::kCanceled);
    const auto exit = *second.Submit(ExitGame{});
    const auto next = queue.TakeReady();
    ASSERT_EQ(next.size(), 1U);
    EXPECT_EQ(next.front().Policy.SessionGeneration, policy.SessionGeneration);
    policy.SessionGeneration = original;
    policy.Active = false;
    queue.Update(policy);
    EXPECT_TRUE(queue.CanExecute(next.front()));
    queue.Finish(exit.Id(), RequestState::kSucceeded, {});
    EXPECT_EQ(exit.State(), RequestState::kSucceeded);
}
} // namespace
} // namespace pg::app
