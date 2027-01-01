#include "AssetFixture.h"
#include "ControlledSource.h"

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <Deployment/Catalog.h>
#include <IoDispatcher.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>

namespace pg::asset::test
{
namespace
{
using task::Priority;

template <class Predicate>
bool Until(Predicate predicate)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds{5};
    while (std::chrono::steady_clock::now() < end)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::yield();
    }
    return false;
}

TEST(AssetIo, SharesAndDemotes)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 3, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto host = std::this_thread::get_id();
    unsigned remainingNotifications{};
    const auto notify = [&](Result<BlockLease> result) noexcept
    {
        EXPECT_EQ(std::this_thread::get_id(), host);
        EXPECT_TRUE(result);
        ++remainingNotifications;
    };
    const auto low = io.Request(*source, kIndex, Priority::kBackground, notify);
    ASSERT_TRUE(low && input.Arrived(1));
    const auto high = io.Request(*source, kIndex, Priority::kHigh, notify);
    const auto critical = io.Request(*source, kIndex, Priority::kCritical, notify);
    ASSERT_TRUE(high && critical);
    EXPECT_EQ(io.EffectivePriority(*low), Priority::kCritical);
    EXPECT_TRUE(io.Cancel(*critical));
    const auto afterCritical = io.EffectivePriority(*low);
    EXPECT_EQ(afterCritical, Priority::kHigh);
    EXPECT_TRUE(io.Cancel(*high));
    const auto afterHigh = io.EffectivePriority(*low);
    EXPECT_EQ(afterHigh, Priority::kBackground);
    EXPECT_NE(input.At(0).Thread, host);
    EXPECT_EQ(input.At(0).Limit, 5U);
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*low) == task::Progress::kCompleted; }));
    EXPECT_FALSE(io.Cancel(*low));
    const auto physicalReads = input.PhysicalReads();
    const auto logicalChecks = io.LogicalChecks();
    EXPECT_EQ(physicalReads, 1U);
    EXPECT_EQ(logicalChecks, 1U);
    EXPECT_EQ(remainingNotifications, 1U);
}

TEST(AssetIo, LateCompletion)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher =
        IoDispatcher::Create(**tasks, {.Operations = 2, .Waiters = 2, .ByteLimit = 10, .Readers = 2});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    unsigned oldAttemptDeliveriesToRetry{};
    unsigned remainingNotifications{};
    const auto old = io.Request(*source, kIndex, Priority::kHigh,
                                [&](Result<BlockLease>) noexcept { ++oldAttemptDeliveriesToRetry; });
    ASSERT_TRUE(old && input.Arrived(1));
    ASSERT_TRUE(io.Cancel(*old));
    const auto retry = io.Request(*source, kIndex, Priority::kCritical,
                                  [&](Result<BlockLease> result) noexcept
                                  {
                                      if (!result)
                                      {
                                          ++oldAttemptDeliveriesToRetry;
                                      }
                                      ++remainingNotifications;
                                  });
    ASSERT_TRUE(retry && input.Arrived(2));
    EXPECT_FALSE(io.Cancel(*old));
    EXPECT_EQ(io.ReservedBytes(), 10U);
    input.Release(1, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*retry) == task::Progress::kCompleted; }));
    EXPECT_EQ(io.ReservedBytes(), 5U);
    input.Release(0, AsBytes("stale"));
    ASSERT_TRUE(Until([&] { return io.TryClose().has_value(); }));
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(oldAttemptDeliveriesToRetry, 0U);
    EXPECT_EQ(remainingNotifications, 1U);
    EXPECT_EQ(input.PhysicalReads(), 2U);
    EXPECT_EQ(io.LogicalChecks(), 1U);
}

TEST(AssetIo, DistinctDomainsAndBatches)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto other = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 3});
    ASSERT_TRUE(source && other && tasks);
    const auto first = IoDispatcher::Create(**tasks, {.Operations = 2, .Waiters = 2, .ByteLimit = 10});
    const auto second = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 5});
    ASSERT_TRUE(first && second);
    unsigned count{};
    const auto notify = [&](Result<BlockLease> result) noexcept
    {
        EXPECT_TRUE(result);
        ++count;
    };
    const auto a = (*first)->Request(*source, kIndex, Priority::kLow, notify);
    const auto b = (*first)->Request(*other, kIndex, Priority::kLow, notify);
    const auto c = (*second)->Request(*source, kIndex, Priority::kLow, notify);
    ASSERT_TRUE(a && b && c);
    EXPECT_FALSE((*first)->Cancel(*c));
    EXPECT_FALSE((*second)->Reprioritize(*a, Priority::kHigh));
    EXPECT_FALSE((*second)->Advance(*b));
    for (std::size_t i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(input.Arrived(i + 1));
        input.Release(i, AsBytes("index"));
    }
    ASSERT_TRUE(Until([&] { return (*first)->PumpCompletions(2) && (*second)->PumpCompletions(1) && count == 3; }));
    EXPECT_EQ(input.PhysicalReads(), 3U);
    EXPECT_EQ((*first)->LogicalChecks(), 2U);
    EXPECT_EQ((*second)->LogicalChecks(), 1U);
}

TEST(AssetIo, CapacityAndLease)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto other = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && other && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    std::optional<BlockLease> first;
    std::optional<BlockLease> second;
    const auto low = io.Request(*source, kIndex, Priority::kBackground,
                                [&](Result<BlockLease> result) noexcept
                                {
                                    if (result)
                                    {
                                        first = std::move(*result);
                                    }
                                });
    ASSERT_TRUE(low && input.Arrived(1));
    const auto guard = std::make_shared<int>();
    const auto refused = [&](const AssetSource& batch)
    { return io.Request(batch, kIndex, Priority::kCritical, [guard](Result<BlockLease>) noexcept { ADD_FAILURE(); }); };
    EXPECT_EQ(refused(*other), std::unexpected(MakeAssetError(AssetError::kCapacityExhausted)));
    const auto high = io.Request(AssetSource{*source}, kIndex, Priority::kHigh,
                                 [&](Result<BlockLease> result) noexcept
                                 {
                                     if (result)
                                     {
                                         second = std::move(*result);
                                     }
                                 });
    ASSERT_TRUE(high);
    EXPECT_EQ(refused(*source), std::unexpected(MakeAssetError(AssetError::kCapacityExhausted)));
    EXPECT_EQ(guard.use_count(), 1);
    EXPECT_EQ(io.EffectivePriority(*low), Priority::kHigh);
    EXPECT_EQ(io.ReservedBytes(), 5U);
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*high) == task::Progress::kCompleted; }));
    ASSERT_TRUE(second);
    EXPECT_FALSE(first);
    EXPECT_EQ((*tasks)->InspectCounts().PendingDelivery, 0U);
    EXPECT_EQ((*tasks)->PumpCompletions(1), 0U);
    EXPECT_EQ(io.Inspect().PendingDelivery, 1U);
    EXPECT_EQ(io.ReservedBytes(), 5U);
    ASSERT_EQ(io.Advance(*low), task::Progress::kCompleted);
    if (!first || !second)
    {
        FAIL() << "Missing block lease";
    }
    auto held = std::move(*second);
    EXPECT_EQ(first->View().data(), held.View().data());
    EXPECT_EQ(input.PhysicalReads(), 1U);
    EXPECT_EQ(io.LogicalChecks(), 1U);
    first.reset();
    EXPECT_EQ(refused(*other), std::unexpected(MakeAssetError(AssetError::kLimitExceeded)));
    EXPECT_TRUE(io.TryClose());
    EXPECT_TRUE(std::ranges::equal(held.View(), AsBytes("index")));
    std::thread release{[lease = std::move(held)] { (void)lease; }};
    release.join();
    EXPECT_EQ(io.ReservedBytes(), 0U);
}

TEST(AssetIo, ExactLengthDigestAndRetry)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto empty = input.Open("");
    const auto huge = input.Open("", std::numeric_limits<std::uint64_t>::max());
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 3});
    ASSERT_TRUE(source && empty && huge && tasks);
    const auto dispatcher = IoDispatcher::Create(
        **tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = std::numeric_limits<std::uint64_t>::max()});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    EXPECT_EQ(io.Request(*huge, kIndex, Priority::kLow, never),
              std::unexpected(MakeAssetError(AssetError::kLimitExceeded)));
    EXPECT_FALSE(io.Request(*empty, {}, Priority::kLow, never));
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(input.PhysicalReads(), 0U);

    const auto read =
        [&](const AssetSource& batch, deployment::Checked<Bytes> reply, std::optional<std::string_view> expected)
    {
        const auto index = input.PhysicalReads();
        unsigned deliveries{};
        const auto notify = [&](Result<BlockLease> result) noexcept
        {
            ++deliveries;
            EXPECT_EQ(result.has_value(), expected.has_value());
            if (result && expected)
            {
                EXPECT_TRUE(std::ranges::equal(result->View(), AsBytes(*expected)));
            }
        };
        const auto ticket = io.Request(batch, kIndex, Priority::kNormal, notify);
        const auto joined = io.Request(batch, kIndex, Priority::kLow, notify);
        ASSERT_TRUE(ticket && joined && input.Arrived(index + 1));
        input.Release(index, std::move(reply));
        ASSERT_TRUE(Until([&] { return io.PumpCompletions(2) && deliveries == 2; }));
        EXPECT_FALSE(io.Advance(*ticket));
        EXPECT_EQ(io.ReservedBytes(), 0U);
    };
    ASSERT_NO_FATAL_FAILURE(read(*source, AsBytes("inde"), {}));
    ASSERT_NO_FATAL_FAILURE(read(*source, AsBytes("index!"), {}));
    ASSERT_NO_FATAL_FAILURE(read(*source,
                                 std::unexpected(deployment::DeploymentError{
                                     .Code = deployment::DeploymentErrorCode::kPath,
                                     .Field = "permission denied",
                                     .Member = "Input/Index.json",
                                 }),
                                 {}));
    EXPECT_EQ(io.LogicalChecks(), 0U);
    ASSERT_NO_FATAL_FAILURE(read(*source, AsBytes("wrong"), {}));
    ASSERT_NO_FATAL_FAILURE(read(*source, AsBytes("index"), "index"));
    ASSERT_NO_FATAL_FAILURE(read(*empty, Bytes{}, ""));
    EXPECT_EQ(input.PhysicalReads(), 6U);
    EXPECT_EQ(io.LogicalChecks(), 3U);
}

TEST(AssetIo, QueueAndClose)
{
    const ControlledSource input;
    const auto source = input.Open();
    ASSERT_TRUE(source);
    const auto* main = source->FindKey("/Game/Action.input");
    ASSERT_NE(main, nullptr);
    const ChunkId product{.Owner = main->Id};
    const ChunkId child{.Owner = ProductId{.Asset = main->Id.Asset, .SubId = 1}};
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    ASSERT_TRUE(tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 3, .Waiters = 4, .ByteLimit = 12});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    const auto started = io.Request(*source, kIndex, Priority::kBackground, never);
    ASSERT_TRUE(started && input.Arrived(1));
    const auto pending = io.Request(*source, child, Priority::kHigh, never);
    const auto selected = io.Request(*source, product, Priority::kBackground, never);
    const auto boost = io.Request(*source, child, Priority::kCritical, never);
    ASSERT_TRUE(pending && selected && boost);
    ASSERT_TRUE(io.Reprioritize(*selected, Priority::kCritical));
    ASSERT_TRUE(io.Cancel(*boost));
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(input.Arrived(2));
    EXPECT_EQ(input.At(1).Name, "Products/main");
    EXPECT_TRUE(io.Cancel(*pending));
    EXPECT_EQ(io.ReservedBytes(), 9U);
    EXPECT_TRUE(io.BeginClose());
    EXPECT_FALSE(io.Request(*source, product, Priority::kLow, never));
    EXPECT_FALSE(io.TryClose());
    EXPECT_EQ(io.ReservedBytes(), 4U);
    input.Release(1, AsBytes("main"));
    ASSERT_TRUE(Until([&] { return io.TryClose().has_value(); }));
    EXPECT_EQ(input.PhysicalReads(), 2U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(io.LogicalChecks(), 0U);
}

TEST(AssetIo, CancelBeforeAndAfterDigest)
{
    const ControlledSource input;
    const auto source = input.Open();
    std::binary_semaphore gate{0};
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 3});
    ASSERT_TRUE(source && tasks);
    const auto blocker = (*tasks)->Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            if (!gate.try_acquire_for(std::chrono::seconds{10}))
            {
                ADD_FAILURE();
            }
            return {};
        },
    });
    ASSERT_TRUE(blocker && Until([&] { return blocker->Inspect() == task::TaskState::kRunning; }));
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    const auto first = io.Request(*source, kIndex, Priority::kLow, never);
    ASSERT_TRUE(first && input.Arrived(1));
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*first) == task::Progress::kAdvanced; }));
    EXPECT_EQ((*tasks)->InspectCounts().Queued, 1U);
    EXPECT_TRUE(io.Reprioritize(*first, Priority::kCritical));
    ASSERT_TRUE(io.Cancel(*first));
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(io.LogicalChecks(), 0U);
    gate.release();
    const auto second = io.Request(*source, kIndex, Priority::kBackground, never);
    ASSERT_TRUE(second && input.Arrived(2));
    input.Release(1, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*second) == task::Progress::kAdvanced; }));
    // 已取消的首个摘要已定向回收，仅剩 blocker 与第二个未被 IO 领取的摘要。
    ASSERT_TRUE(Until([&] { return (*tasks)->InspectCounts().PendingDelivery == 2; }));
    ASSERT_EQ((*tasks)->PumpCompletions(3), 2U);
    EXPECT_TRUE(io.Cancel(*second));
    EXPECT_EQ(io.PumpCompletions(1), 0U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(io.LogicalChecks(), 1U);
}

TEST(AssetIo, FullTaskScheduler)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    unsigned unrelated{};
    const auto task = (*tasks)->Submit({
        .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
        .Completion = [&](task::TaskOutcome) noexcept { ++unrelated; },
    });
    ASSERT_TRUE(task);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    unsigned count{};
    const auto first =
        io.Request(*source, kIndex, Priority::kLow,
                   [&](Result<BlockLease> result) noexcept
                   {
                       EXPECT_EQ(result, std::unexpected(task::MakeTaskError(task::TaskError::kCapacityExhausted)));
                       ++count;
                   });
    ASSERT_TRUE(first && input.Arrived(1));
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*first) == task::Progress::kCompleted; }));
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(unrelated, 0U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(io.LogicalChecks(), 0U);
    ASSERT_TRUE(Until([&] { return (*tasks)->PumpCompletions(1) == 1U; }));
    const auto retry = io.Request(*source, kIndex, Priority::kHigh,
                                  [&](Result<BlockLease> result) noexcept
                                  {
                                      EXPECT_TRUE(result);
                                      ++count;
                                  });
    ASSERT_TRUE(retry && input.Arrived(2));
    input.Release(1, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*retry) == task::Progress::kCompleted; }));
    EXPECT_EQ(count, 2U);
    EXPECT_EQ(unrelated, 1U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(io.LogicalChecks(), 1U);
}

TEST(AssetIo, BackgroundProgress)
{
    const ControlledSource input;
    const auto initial = input.Open("a");
    const auto background = input.Open("bb");
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(initial && background && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 12, .Waiters = 12, .ByteLimit = 33});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    ASSERT_TRUE(io.Request(*initial, kIndex, Priority::kNormal, never));
    ASSERT_TRUE(input.Arrived(1));
    ASSERT_TRUE(io.Request(*background, kIndex, Priority::kBackground, never));
    for (std::size_t i = 0; i < 10; ++i)
    {
        const auto source = input.Open("ccc");
        ASSERT_TRUE(source && io.Request(*source, kIndex, Priority::kCritical, never));
    }
    input.Release(0, AsBytes("a"));
    for (std::size_t i = 1; i <= 8; ++i)
    {
        ASSERT_TRUE(input.Arrived(i + 1));
        EXPECT_EQ(input.At(i).Limit, i == 8 ? 2U : 3U);
        if (i == 8)
        {
            ASSERT_TRUE(io.BeginClose());
        }
        input.Release(i, AsBytes(i == 8 ? "bb" : "ccc"));
    }
    ASSERT_TRUE(Until([&] { return io.TryClose().has_value(); }));
    EXPECT_EQ(input.PhysicalReads(), 9U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
}

TEST(AssetIo, HostClaimsIndividually)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    ReadTicket pending;
    const auto first = io.Request(*source, kIndex, Priority::kLow,
                                  [&](Result<BlockLease> result) noexcept
                                  {
                                      EXPECT_TRUE(result);
                                      EXPECT_EQ(io.Advance(pending),
                                                std::unexpected(task::MakeTaskError(task::TaskError::kReentrant)));
                                      EXPECT_TRUE(io.Cancel(pending));
                                  });
    const auto second = io.Request(*source, kIndex, Priority::kLow, [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(first && second && input.Arrived(1));
    pending = *second;
    std::thread worker{
        [&] { EXPECT_EQ(io.Cancel(*first), std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread))); }};
    worker.join();
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.PumpCompletions(2) == 1U; }));
    EXPECT_FALSE(io.Cancel(pending));
    EXPECT_EQ(io.ReservedBytes(), 0U);
}

TEST(AssetIo, RetryFromSharedFailure)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    unsigned failures{};
    unsigned successes{};
    const auto retry = [&](Result<BlockLease> result) noexcept
    {
        EXPECT_EQ(result, std::unexpected(MakeAssetError(AssetError::kReadFailed)));
        if (++failures == 1)
        {
            EXPECT_EQ(io.ReservedBytes(), 0U);
        }
        EXPECT_TRUE(io.Request(*source, kIndex, Priority::kHigh,
                               [&](Result<BlockLease> fresh) noexcept
                               {
                                   EXPECT_TRUE(fresh);
                                   ++successes;
                               }));
    };
    const auto first = io.Request(*source, kIndex, Priority::kLow, retry);
    const auto second = io.Request(*source, kIndex, Priority::kLow, retry);
    ASSERT_TRUE(first && second && input.Arrived(1));
    input.Release(0, AsBytes("wrong"));
    ASSERT_TRUE(Until([&] { return io.Advance(*first) == task::Progress::kCompleted; }));
    EXPECT_FALSE(io.Request(*source, kIndex, Priority::kLow, retry));
    EXPECT_EQ(io.PumpCompletions(1), 1U);
    EXPECT_FALSE(io.Cancel(*second));
    EXPECT_EQ(failures, 2U);
    EXPECT_EQ(successes, 0U);
    ASSERT_TRUE(input.Arrived(2));
    input.Release(1, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.PumpCompletions(2) && successes == 2; }));
    EXPECT_EQ(input.PhysicalReads(), 2U);
    EXPECT_EQ(io.LogicalChecks(), 2U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
}

TEST(AssetIo, LimitedDeliveryFairness)
{
    const ControlledSource input;
    const auto first = input.Open();
    const auto second = input.Open();
    const auto last = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 5});
    ASSERT_TRUE(first && second && last && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 3, .Waiters = 3, .ByteLimit = 20});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    unsigned renewals{};
    unsigned lastDeliveries{};
    const auto subscribe = [&](const AssetSource& batch)
    {
        return io.Request(batch, kIndex, Priority::kHigh,
                          [&, batch](Result<BlockLease> result) noexcept
                          {
                              EXPECT_TRUE(result);
                              ++renewals;
                              EXPECT_TRUE(io.Request(batch, kIndex, Priority::kHigh,
                                                     [](Result<BlockLease> fresh) noexcept { EXPECT_TRUE(fresh); }));
                          });
    };
    ASSERT_TRUE(subscribe(*first) && subscribe(*second));
    ASSERT_TRUE(io.Request(*last, kIndex, Priority::kLow,
                           [&](Result<BlockLease> result) noexcept
                           {
                               EXPECT_TRUE(result);
                               ++lastDeliveries;
                           }));
    for (std::size_t i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(input.Arrived(i + 1));
        input.Release(i, AsBytes("index"));
    }
    // 定向控制所有原请求及重提请求的就绪顺序，保证每轮领取前都有较小的键就绪。
    const auto ready = [&](std::size_t count)
    { return Until([&] { return io.PumpCompletions(0) && io.Inspect().PendingDelivery == count; }); };
    ASSERT_TRUE(ready(3));
    for (unsigned i = 0; i < 3; ++i)
    {
        const auto before = renewals;
        ASSERT_EQ(io.PumpCompletions(1), 1U);
        if (renewals != before)
        {
            ASSERT_TRUE(input.Arrived(3 + renewals));
            input.Release(2 + renewals, AsBytes("index"));
            ASSERT_TRUE(ready(3 + renewals - (i + 1)));
        }
    }
    EXPECT_EQ(lastDeliveries, 1U);
    EXPECT_EQ(renewals, 2U);
}

TEST(AssetIo, ReentrantTaskAdvance)
{
    const ControlledSource input;
    const auto source = input.Open();
    std::binary_semaphore gate{0};
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 3});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    unsigned count{};
    const auto ticket = io.Request(*source, kIndex, Priority::kLow,
                                   [&](Result<BlockLease> result) noexcept
                                   {
                                       EXPECT_TRUE(result);
                                       ++count;
                                   });
    ASSERT_TRUE(ticket && input.Arrived(1));
    const auto trigger = (*tasks)->Submit({
        .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
        .Completion = [&](task::TaskOutcome) noexcept
        { EXPECT_EQ(io.Advance(*ticket), std::unexpected(task::MakeTaskError(task::TaskError::kReentrant))); },
    });
    ASSERT_TRUE(trigger && Until([&] { return trigger->Inspect() == task::TaskState::kSucceeded; }));
    const auto blocker = (*tasks)->Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            if (!gate.try_acquire_for(std::chrono::seconds{10}))
            {
                ADD_FAILURE();
            }
            return {};
        },
    });
    ASSERT_TRUE(blocker && Until([&] { return blocker->Inspect() == task::TaskState::kRunning; }));
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*ticket) == task::Progress::kAdvanced; }));
    EXPECT_EQ((*tasks)->PumpCompletions(1), 1U);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(io.ReservedBytes(), 5U);
    EXPECT_EQ(io.Advance(*ticket), task::Progress::kCompleted);
    gate.release();
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(io.LogicalChecks(), 1U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
}

TEST(AssetIo, CancelQueuedDeliveryKeepsReplacement)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 2});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 10});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto old =
        io.Request(*source, kIndex, Priority::kBackground, [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(old && input.Arrived(1));
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.Advance(*old) == task::Progress::kAdvanced; }));
    ASSERT_TRUE(Until([&] { return (*tasks)->InspectCounts().PendingDelivery == 1; }));
    unsigned deliveries{};
    const auto fresh = io.Request(*source, kIndex, Priority::kHigh,
                                  [&](Result<BlockLease> result) noexcept
                                  {
                                      EXPECT_TRUE(result);
                                      ++deliveries;
                                  });
    ASSERT_TRUE(fresh);
    EXPECT_EQ(io.ReservedBytes(), 10U);
    EXPECT_TRUE(io.Cancel(*old));
    EXPECT_EQ(io.ReservedBytes(), 5U);
    ASSERT_TRUE(input.Arrived(2));
    input.Release(1, AsBytes("index"));
    ASSERT_TRUE(Until([&] { return io.PumpCompletions(1) == 1U; }));
    EXPECT_EQ(deliveries, 1U);
    EXPECT_EQ(input.PhysicalReads(), 2U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
}
} // namespace
} // namespace pg::asset::test
