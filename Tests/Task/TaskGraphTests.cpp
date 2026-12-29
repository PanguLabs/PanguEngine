#include <TaskScheduler.h>

#include <Error.h>
#include <Result.h>
#include <TaskError.h>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <expected>
#include <gtest/gtest.h>
#include <semaphore>
#include <stop_token>
#include <vector>

namespace pg::task
{
namespace
{
using TestClock = std::chrono::steady_clock;
constexpr auto kTimeout = std::chrono::seconds{5};
constexpr Error kFirstError{ErrorDomainId::Constant<0x5441534b54455354ULL>(), 1};
constexpr Error kSecondError{kFirstError.Domain(), 2};

Status Succeed([[maybe_unused]] const std::stop_token& stop) noexcept { return {}; }

struct Gate
{
    // 超时后下一项仍可能启动，允许尚未消费的通知累积。
    std::counting_semaphore<> Started{0};
    std::counting_semaphore<> Release{0};

    void Block()
    {
        Started.release();
        EXPECT_TRUE(Release.try_acquire_for(kTimeout));
    }
};

void CheckFanIn(bool fail, bool close)
{
    Gate gate;
    std::atomic<std::size_t> skippedRuns{};
    std::size_t notifications{};
    std::size_t cNotifications{};
    std::size_t dNotifications{};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 4});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    const auto a = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            gate.Block();
            if (fail)
            {
                return std::unexpected(kFirstError);
            }
            return {};
        },
    });
    ASSERT_TRUE(a);
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    const auto skipped = [&](const std::stop_token&) noexcept -> Status
    {
        ++skippedRuns;
        return {};
    };
    auto b = pool.Submit({
        .Work = skipped,
        .Completion =
            [&](TaskOutcome result) noexcept
        {
            ++notifications;
            EXPECT_EQ(result.State, TaskState::kCancelled);
        },
    });
    ASSERT_TRUE(b);
    const auto check = [fail](TaskOutcome result) noexcept
    {
        EXPECT_EQ(result.State, fail ? TaskState::kFailed : TaskState::kCancelled);
        EXPECT_EQ(result.Failure, fail ? kFirstError : MakeTaskError(TaskError::kCancelled));
    };
    const auto c = pool.Submit({
        .Work = skipped,
        .Completion =
            [&, check](TaskOutcome outcome) noexcept
        {
            ++cNotifications;
            check(outcome);
        },
        .Prerequisites = {b->Ticket(), a->Ticket(), b->Ticket()},
    });
    ASSERT_TRUE(c);
    const auto d = pool.Submit({
        .Work = skipped,
        .Completion =
            [&, check](TaskOutcome outcome) noexcept
        {
            ++dNotifications;
            check(outcome);
        },
        .Prerequisites = {c->Ticket()},
    });
    ASSERT_TRUE(d);
    EXPECT_EQ(pool.Submit({.Work = skipped}), std::unexpected(MakeTaskError(TaskError::kCapacityExhausted)));
    ASSERT_TRUE(b->Cancel());
    EXPECT_EQ(b->Inspect(), TaskState::kCancelled);
    EXPECT_EQ(c->Inspect(), TaskState::kQueued);
    EXPECT_EQ(pool.Advance(b->Ticket()), Progress::kCancelled);
    if (close)
    {
        EXPECT_EQ(pool.TryClose(), std::unexpected(MakeTaskError(TaskError::kBusy)));
    }
    gate.Release.release();
    const auto result = pool.Wait(d->Ticket(), TestClock::now() + kTimeout);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->State, fail ? TaskState::kFailed : TaskState::kCancelled);
    EXPECT_EQ(skippedRuns, 0U);
    EXPECT_EQ(notifications + cNotifications + dNotifications, 0U);
    EXPECT_EQ(pool.PumpCompletions(4), 4U);
    EXPECT_EQ(notifications, 1U);
    EXPECT_EQ(cNotifications, 1U);
    EXPECT_EQ(dNotifications, 1U);
    EXPECT_EQ(pool.PumpCompletions(4), 0U);
    EXPECT_TRUE(pool.TryClose());
}

TEST(TaskGraph, FanInOnClose)
{
    CheckFanIn(true, true);
    CheckFanIn(false, true);
    CheckFanIn(false, false);
}

TEST(TaskGraph, DeclaredFailureOrder)
{
    Gate gate;
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 4});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    const auto first = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            gate.Block();
            return std::unexpected(kFirstError);
        },
    });
    ASSERT_TRUE(first);
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    const auto second =
        pool.Submit({.Work = [](const std::stop_token&) noexcept -> Status { return std::unexpected(kSecondError); }});
    ASSERT_TRUE(second);
    const auto child = pool.Submit({.Work = Succeed, .Prerequisites = {first->Ticket(), second->Ticket()}});
    ASSERT_TRUE(child);
    EXPECT_EQ(pool.Advance(child->Ticket()), Progress::kAdvanced);
    EXPECT_EQ(second->Inspect(), TaskState::kFailed);
    EXPECT_EQ(child->Inspect(), TaskState::kQueued);
    EXPECT_EQ(pool.Advance(child->Ticket()), Progress::kWaiting);
    EXPECT_EQ(pool.Wait(child->Ticket(), TestClock::now()), std::unexpected(MakeTaskError(TaskError::kTimedOut)));
    EXPECT_EQ(pool.PumpCompletions(1), 1U);
    gate.Release.release();
    const auto result = pool.Wait(child->Ticket(), TestClock::now() + kTimeout);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->Failure, kFirstError);
    EXPECT_EQ(pool.Advance(child->Ticket()), std::unexpected(kFirstError));
    const auto late = pool.Submit({.Work = Succeed, .Prerequisites = {child->Ticket()}});
    ASSERT_TRUE(late);
    EXPECT_EQ(pool.Advance(late->Ticket()), std::unexpected(kFirstError));
}

TEST(TaskGraph, DirectedWait)
{
    Gate gate;
    std::atomic<std::size_t> unrelated{};
    std::size_t notifications{};
    std::vector<int> order;
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 4});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    const auto blocker = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            gate.Block();
            return {};
        },
    });
    ASSERT_TRUE(blocker);
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    ASSERT_TRUE(pool.Submit({.Work = [&](const std::stop_token&) noexcept -> Status
                             {
                                 ++unrelated;
                                 return {};
                             },
                             .Priority = Priority::kCritical}));
    const auto first = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            EXPECT_EQ(pool.Wait(blocker->Ticket(), TestClock::now() + kTimeout),
                      std::unexpected(MakeTaskError(TaskError::kReentrant)));
            order.push_back(1);
            return {};
        },
        .Completion = [&](TaskOutcome) noexcept { ++notifications; },
    });
    ASSERT_TRUE(first);
    const auto target = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            order.push_back(2);
            return {};
        },
        .Prerequisites = {first->Ticket()},
    });
    ASSERT_TRUE(target);
    const auto result = pool.Wait(target->Ticket(), TestClock::now() + kTimeout);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->State, TaskState::kSucceeded);
    EXPECT_EQ(pool.Advance(target->Ticket()), Progress::kCompleted);
    EXPECT_EQ(order, (std::vector<int>{1, 2}));
    EXPECT_EQ(unrelated, 0U);
    EXPECT_EQ(notifications, 0U);
    EXPECT_EQ(pool.PumpCompletions(4), 2U);
    EXPECT_EQ(notifications, 1U);
    gate.Release.release();
}

TEST(TaskGraph, BoundedFairness)
{
    Gate gate;
    std::size_t starts{};
    std::size_t backgroundStart{};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 4});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    const auto submit = [&](Priority priority)
    {
        return pool.Submit({
            .Work = [&, priority](const std::stop_token&) noexcept -> Status
            {
                ++starts;
                if (priority == Priority::kBackground)
                {
                    backgroundStart = starts;
                }
                gate.Block();
                return {};
            },
            .Priority = priority,
        });
    };

    ASSERT_TRUE(submit(Priority::kHigh));
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    ASSERT_TRUE(submit(Priority::kBackground));
    ASSERT_TRUE(submit(Priority::kHigh));
    ASSERT_TRUE(submit(Priority::kHigh));

    // 每次让下一项开始，再交付上一项并补满 High。每次出队时都有 High 可选。
    for (std::size_t next = 2; next <= 9; ++next)
    {
        gate.Release.release();
        ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
        ASSERT_EQ(pool.PumpCompletions(1), 1U);
        ASSERT_TRUE(submit(Priority::kHigh));
    }
    EXPECT_EQ(backgroundStart, 9U);
    EXPECT_EQ(pool.TryClose(), std::unexpected(MakeTaskError(TaskError::kBusy)));
    gate.Release.release();
}

TEST(TaskGraph, ReprioritizeQueuedWork)
{
    Gate gate;
    std::vector<std::size_t> order;
    std::binary_semaphore finished{0};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 13});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    ASSERT_TRUE(pool.Submit({.Work = [&](const std::stop_token&) noexcept -> Status
                             {
                                 gate.Block();
                                 return {};
                             }}));
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    for (std::size_t i = 0; i < 12; ++i)
    {
        const auto handle = pool.Submit({
            .Work = [&, i](const std::stop_token&) noexcept -> Status
            {
                order.push_back(i);
                if (order.size() == 12)
                {
                    finished.release();
                }
                return {};
            },
            .Priority = i == 0 ? Priority::kBackground : Priority::kHigh,
        });
        ASSERT_TRUE(handle);
        if (i == 1)
        {
            EXPECT_TRUE(pool.SetPriority(handle->Ticket(), Priority::kLow));
        }
        if (i == 11)
        {
            EXPECT_TRUE(pool.SetPriority(handle->Ticket(), Priority::kCritical));
        }
    }
    gate.Release.release();
    ASSERT_TRUE(finished.try_acquire_for(kTimeout));
    EXPECT_EQ(order, (std::vector<std::size_t>{11, 2, 3, 4, 5, 6, 7, 0, 8, 9, 10, 1}));
}

TEST(TaskGraph, TicketLifetimeAndResubmission)
{
    std::size_t notifications{};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    auto other = TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    ASSERT_TRUE(scheduler && other);
    auto& pool = **scheduler;
    const auto first = pool.Submit({
        .Work = Succeed,
        .Completion =
            [&](TaskOutcome) noexcept
        {
            ++notifications;
            EXPECT_TRUE(pool.Submit({.Work = Succeed}));
            EXPECT_EQ(pool.Advance({}), std::unexpected(MakeTaskError(TaskError::kReentrant)));
        },
    });
    ASSERT_TRUE(first);
    const auto ticket = first->Ticket();
    const auto invalid = std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
    EXPECT_EQ((*other)->Submit({.Work = Succeed, .Prerequisites = {ticket}}), invalid);
    EXPECT_EQ((*other)->Advance(ticket), invalid);
    EXPECT_EQ(pool.SetPriority({}, Priority::kLow), invalid);
    EXPECT_EQ(pool.Submit({.Work = Succeed, .Prerequisites = {ticket, {}}}), invalid);
    ASSERT_TRUE(pool.Wait(ticket, TestClock::now() + kTimeout));
    ASSERT_EQ(pool.PumpCompletions(1), 1U);
    EXPECT_EQ(notifications, 1U);
    EXPECT_EQ(first->Inspect(), TaskState::kSucceeded);
    ASSERT_TRUE(pool.Submit({.Work = Succeed}));
    EXPECT_EQ(pool.Wait(ticket, TestClock::now() + kTimeout), invalid);
    EXPECT_EQ(pool.SetPriority(ticket, Priority::kHigh), invalid);
}

TEST(TaskGraph, WorkerWaitAndCooperativeCancel)
{
    Gate gate;
    std::atomic<bool> stopped{};
    std::size_t notifications{};
    TaskTicket self;
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    auto handle = pool.Submit({
        .Work = [&](const std::stop_token& stop) noexcept -> Status
        {
            const std::stop_callback onStop(stop,
                                            [&] noexcept
                                            {
                                                EXPECT_TRUE(pool.SetPriority(self, Priority::kHigh));
                                                EXPECT_EQ(pool.Advance(self),
                                                          std::unexpected(MakeTaskError(TaskError::kReentrant)));
                                            });
            gate.Block();
            stopped = stop.stop_requested();
            EXPECT_EQ(pool.Wait(self, TestClock::now() + kTimeout),
                      std::unexpected(MakeTaskError(TaskError::kWrongThread)));
            return {};
        },
        .Completion =
            [&](TaskOutcome outcome) noexcept
        {
            EXPECT_EQ(outcome.State, TaskState::kCancelled);
            ++notifications;
        },
    });
    ASSERT_TRUE(handle);
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    self = handle->Ticket();
    ASSERT_TRUE(handle->Cancel());
    EXPECT_EQ(handle->Inspect(), TaskState::kRunning);
    gate.Release.release();
    ASSERT_TRUE(pool.Wait(self, TestClock::now() + kTimeout));
    EXPECT_TRUE(stopped);
    EXPECT_EQ(handle->Inspect(), TaskState::kCancelled);
    ASSERT_TRUE(handle->Cancel());
    EXPECT_EQ(pool.PumpCompletions(1), 1U);
    EXPECT_EQ(pool.PumpCompletions(1), 0U);
    EXPECT_EQ(notifications, 1U);
}

TEST(TaskGraph, CloseCancelsQueuedWork)
{
    Gate gate;
    std::atomic<std::size_t> skippedRuns{};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 4});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    auto running = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            gate.Block();
            return {};
        },
    });
    ASSERT_TRUE(running);
    ASSERT_TRUE(gate.Started.try_acquire_for(kTimeout));
    const auto queued = pool.Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            ++skippedRuns;
            return {};
        },
    });
    ASSERT_TRUE(queued);
    EXPECT_EQ(pool.TryClose(), std::unexpected(MakeTaskError(TaskError::kBusy)));
    EXPECT_EQ(queued->Inspect(), TaskState::kCancelled);
    gate.Release.release();
    ASSERT_TRUE(pool.Wait(running->Ticket(), TestClock::now() + kTimeout));
    ASSERT_TRUE(running->Cancel());
    EXPECT_EQ(running->Inspect(), TaskState::kSucceeded);
    EXPECT_EQ(pool.PumpCompletions(4), 2U);
    EXPECT_EQ(skippedRuns, 0U);
    EXPECT_TRUE(pool.TryClose());
}

TEST(TaskGraph, CancelRacesFinish)
{
    std::barrier start{2};
    std::size_t notifications{};
    auto scheduler = TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(scheduler);
    auto& pool = **scheduler;
    for (std::size_t iteration = 0; iteration < 32; ++iteration)
    {
        auto handle = pool.Submit({
            .Work = [&](const std::stop_token&) noexcept -> Status
            {
                start.arrive_and_wait();
                return {};
            },
            .Completion = [&](TaskOutcome) noexcept { ++notifications; },
        });
        ASSERT_TRUE(handle);
        start.arrive_and_wait();
        ASSERT_TRUE(handle->Cancel());
        const auto result = pool.Wait(handle->Ticket(), TestClock::now() + kTimeout);
        ASSERT_TRUE(result);
        EXPECT_TRUE(result->State == TaskState::kSucceeded || result->State == TaskState::kCancelled);
        ASSERT_TRUE(handle->Cancel());
        EXPECT_EQ(handle->Inspect(), result->State);
        EXPECT_EQ(pool.PumpCompletions(2), 1U);
        EXPECT_EQ(notifications, iteration + 1);
    }
}
} // namespace
} // namespace pg::task
