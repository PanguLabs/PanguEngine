#include "AssetFixture.h"
#include "ControlledSource.h"

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <BlockRead.h>
#include <Deployment/AssetSourceAdapter.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <IoDispatcher.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <memory>
#include <mutex>
#include <semaphore>
#include <stop_token>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace pg::asset::detail
{
struct BlockReadTestAccess
{
    // 在宿主提交摘要前设置，不额外持有尝试或字节预留。
    static void HoldDigest(const ReadTicket& ticket, DigestGate& gate)
    {
        const auto read = ticket.Attempt.lock();
        ASSERT_TRUE(read && !read->Digest);
        read->Gate = &gate;
    }
};
} // namespace pg::asset::detail

namespace pg::asset::test
{
namespace
{
using Clock = std::chrono::steady_clock;
using task::MakeTaskError;
using task::Priority;
using task::TaskError;

Clock::time_point Deadline() { return Clock::now() + std::chrono::seconds{5}; }

template <class Predicate>
bool Await(Predicate predicate)
{
    const auto end = Deadline();
    while (!predicate())
    {
        if (Clock::now() >= end)
        {
            return false;
        }
        std::this_thread::yield();
    }
    return true;
}

TEST(AssetIo, OneWorkerTakeover)
{
    const ControlledSource input;
    const auto source = input.Open();
    unsigned unrelatedCallbacks{};
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    const auto unrelated = (*tasks)->Submit({
        .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
        .Completion = [&](task::TaskOutcome) noexcept { ++unrelatedCallbacks; },
    });
    ASSERT_TRUE(unrelated && (*tasks)->Wait(unrelated->Ticket(), Deadline()));
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 3, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    Bytes asyncBytes;
    unsigned delivered{};
    const auto background = io.Request(*source, kIndex, Priority::kBackground,
                                       [&](Result<BlockLease> result) noexcept
                                       {
                                           ++delivered;
                                           ASSERT_TRUE(result);
                                           asyncBytes.assign(result->View().begin(), result->View().end());
                                       });
    ASSERT_TRUE(background && input.Arrived(1));
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    const auto sync = io.Request(*source, kIndex, Priority::kCritical, never);
    ASSERT_TRUE(sync);
    const auto* product = source->FindKey("/Game/Action.input");
    ASSERT_NE(product, nullptr);
    EXPECT_EQ(io.Request(*source, {.Owner = product->Id}, Priority::kHigh, never),
              std::unexpected(MakeAssetError(AssetError::kCapacityExhausted)));
    EXPECT_EQ(io.Inspect().Waiters, 2U);
    input.Release(0, AsBytes("index"));
    const auto result = io.Wait(*sync, Deadline());
    ASSERT_TRUE(result);
    const Bytes syncBytes{result->View().begin(), result->View().end()};
    EXPECT_EQ(syncBytes, AsBytes("index"));
    EXPECT_EQ(delivered, 0U);
    EXPECT_EQ(io.Inspect().PendingDelivery, 1U);
    EXPECT_FALSE(io.Cancel(*sync));
    EXPECT_EQ(io.PumpCompletions(2), 1U);
    EXPECT_EQ(delivered, 1U);
    EXPECT_EQ(syncBytes, asyncBytes);
    const auto readerStarts = io.Inspect().ReaderStarts;
    const auto hashStarts = io.Inspect().HashStarts;
    EXPECT_EQ(readerStarts, 1U);
    EXPECT_EQ(hashStarts, 1U);
    EXPECT_EQ(input.PhysicalReads(), 1U);
    EXPECT_EQ(unrelatedCallbacks, 0U);
    EXPECT_EQ((*tasks)->PumpCompletions(1), 1U);
    EXPECT_EQ(unrelatedCallbacks, 1U);
}

TEST(AssetIo, DrainAfterCancel)
{
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto never = [](Result<BlockLease>) noexcept { ADD_FAILURE(); };
    const auto first = io.Request(*source, kIndex, Priority::kBackground, never);
    ASSERT_TRUE(first && input.Arrived(1));
    const auto second = io.Request(*source, kIndex, Priority::kHigh, never);
    ASSERT_TRUE(second && io.Cancel(*first));
    EXPECT_EQ(io.Wait(*second, Clock::now()), std::unexpected(MakeTaskError(TaskError::kTimedOut)));
    EXPECT_TRUE(io.Cancel(*second));
    const bool firstCloseBusy = io.TryClose() == std::unexpected(MakeTaskError(TaskError::kBusy));
    EXPECT_TRUE(firstCloseBusy);
    EXPECT_EQ(io.Inspect().InFlight, 1U);
    EXPECT_EQ(io.ReservedBytes(), 5U);
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Await([&] { return io.TryClose().has_value(); }));
    const auto reservedAfterDrain = io.ReservedBytes();
    EXPECT_EQ(reservedAfterDrain, 0U);
    EXPECT_EQ(io.Inspect().InFlight, 0U);
    EXPECT_EQ(io.Inspect().HashStarts, 0U);
    EXPECT_EQ(io.Inspect().Waiters, 0U);
    EXPECT_EQ(io.Inspect().PendingDelivery, 0U);
    EXPECT_TRUE((*tasks)->TryClose());
}

TEST(AssetIo, TargetOnlyAndRetry)
{
    const ControlledSource input;
    const auto source = input.Open();
    std::binary_semaphore started{0};
    std::binary_semaphore release{0};
    unsigned unrelatedCallbacks{};
    unsigned notified{};
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 3});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto background = io.Request(*source, kIndex, Priority::kBackground,
                                       [&](Result<BlockLease> result) noexcept
                                       {
                                           ASSERT_TRUE(result);
                                           ++notified;
                                       });
    ASSERT_TRUE(background && input.Arrived(1));
    const auto sync =
        io.Request(*source, kIndex, Priority::kCritical, [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(sync);
    std::thread other{
        [&] { EXPECT_EQ(io.Wait(*sync, Deadline()), std::unexpected(MakeTaskError(TaskError::kWrongThread))); }};
    other.join();
    EXPECT_EQ(io.Wait(*sync, Clock::now() + std::chrono::milliseconds{2}),
              std::unexpected(MakeTaskError(TaskError::kTimedOut)));
    const auto trigger = (*tasks)->Submit({
        .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
        .Completion =
            [&](task::TaskOutcome) noexcept
        {
            ++unrelatedCallbacks;
            EXPECT_EQ(io.Wait(*background, Deadline()), std::unexpected(MakeTaskError(TaskError::kReentrant)));
        },
    });
    ASSERT_TRUE(trigger && (*tasks)->Wait(trigger->Ticket(), Deadline()));
    EXPECT_EQ((*tasks)->ReleaseCompletion(trigger->Ticket()), std::unexpected(MakeTaskError(TaskError::kBusy)));
    const auto worker = (*tasks)->Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            started.release();
            EXPECT_TRUE(release.try_acquire_for(std::chrono::seconds{10}));
            return {};
        },
    });
    ASSERT_TRUE(worker && started.try_acquire_until(Deadline()));
    input.Release(0, AsBytes("index"));
    ASSERT_TRUE(Await([&] { return io.Advance(*sync) == task::Progress::kAdvanced; }));
    ASSERT_EQ((*tasks)->InspectCounts().Queued, 1U);
    ASSERT_TRUE(io.Wait(*sync, Deadline()));
    EXPECT_EQ(unrelatedCallbacks, 0U);
    EXPECT_EQ(notified, 0U);
    EXPECT_EQ((*tasks)->InspectCounts().PendingDelivery, 1U);
    EXPECT_EQ((*tasks)->PumpCompletions(1), 1U);
    EXPECT_EQ(unrelatedCallbacks, 1U);
    EXPECT_EQ(io.PumpCompletions(1), 1U);
    EXPECT_EQ(notified, 1U);
    EXPECT_EQ(io.Inspect().HashStarts, 1U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
    release.release();
    ASSERT_TRUE((*tasks)->Wait(worker->Ticket(), Deadline()));
    EXPECT_TRUE((*tasks)->ReleaseCompletion(worker->Ticket()));
    EXPECT_FALSE((*tasks)->ReleaseCompletion(worker->Ticket()));
}

TEST(AssetIo, CancelRunningDigest)
{
    // 同步点借给本次尝试，存活至 Dispatcher 与 Task 排空之后。
    detail::DigestGate gate;
    const ControlledSource input;
    const auto source = input.Open();
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(source && tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    auto& io = **dispatcher;
    const auto ticket = io.Request(*source, kIndex, Priority::kLow, [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(ticket && input.Arrived(1));
    ASSERT_NO_FATAL_FAILURE(detail::BlockReadTestAccess::HoldDigest(*ticket, gate));
    input.Release(0, AsBytes("index"));
    {
        // 在真实摘要返回后、Task 发布终态前停住 Worker。致命断言退出同样先放行。
        const std::scoped_lock hold(gate.Release);
        ASSERT_TRUE(Await([&] { return io.Advance(*ticket) == task::Progress::kAdvanced; }));
        ASSERT_TRUE(gate.Verified.try_acquire_until(Deadline()));
        ASSERT_EQ(io.LogicalChecks(), 1U);
        ASSERT_EQ((*tasks)->InspectCounts().Running, 1U);
        ASSERT_TRUE(io.Cancel(*ticket));
        EXPECT_EQ(io.TryClose(), std::unexpected(MakeTaskError(TaskError::kBusy)));
        EXPECT_EQ(io.ReservedBytes(), 5U);
        EXPECT_EQ(io.Inspect().Waiters, 0U);
        EXPECT_EQ(io.Inspect().InFlight, 1U);
    }
    ASSERT_TRUE(Await([&] { return io.TryClose().has_value(); }));
    EXPECT_EQ(io.ReservedBytes(), 0U);
    EXPECT_EQ(io.Inspect().InFlight, 0U);
    EXPECT_EQ(io.Inspect().HashStarts, 1U);
    EXPECT_TRUE((*tasks)->TryClose());
}

// 仿压缩包后端只向上层交付逻辑字节。每次底层短读至多返回两个字节。
deployment::Source ShortReads(Bytes bytes)
{
    return deployment::Source{
        [bytes = std::move(bytes)](std::string_view name, std::uint64_t limit) -> deployment::Checked<Bytes>
        {
            EXPECT_EQ(name, "Input/index.json");
            EXPECT_EQ(limit, 5U);
            Bytes result;
            auto remaining = ByteView{bytes};
            while (!remaining.empty())
            {
                const auto part = remaining.first(std::min<std::size_t>(2, remaining.size()));
                result.insert(result.end(), part.begin(), part.end());
                remaining = remaining.subspan(part.size());
            }
            return result;
        }};
}

void CheckVector(IoDispatcher& io, deployment::DeploymentView view, std::string_view input)
{
    const auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(view)));
    ASSERT_TRUE(source);
    const auto before = io.Inspect();
    const auto sync = io.Request(*source, kIndex, Priority::kHigh, [](Result<BlockLease>) noexcept { ADD_FAILURE(); });
    ASSERT_TRUE(sync);
    {
        const auto result = io.Wait(*sync, Deadline());
        if (input == "index")
        {
            ASSERT_TRUE(result);
            EXPECT_TRUE(std::ranges::equal(result->View(), AsBytes("index")));
        }
        else
        {
            EXPECT_EQ(result, std::unexpected(MakeAssetError(input.size() > 5 ? AssetError::kLimitExceeded
                                                                              : AssetError::kReadFailed)));
        }
    }
    EXPECT_EQ(io.Inspect().ReaderStarts, before.ReaderStarts + 1);
    EXPECT_EQ(io.Inspect().HashStarts, before.HashStarts + (input.size() == 5 ? 1 : 0));
    EXPECT_EQ(io.Inspect().Waiters, 0U);
    EXPECT_EQ(io.ReservedBytes(), 0U);
}

TEST(AssetIo, SameVectorsInOneSlot)
{
    const auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 1});
    ASSERT_TRUE(tasks);
    const auto dispatcher = IoDispatcher::Create(**tasks, {.Operations = 1, .Waiters = 1, .ByteLimit = 5});
    ASSERT_TRUE(dispatcher);
    for (const std::string_view input : {"index", "inde", "wrong", "index!", "index"})
    {
        SCOPED_TRACE(input);
        const Bundle bundle;
        auto memory = bundle.Open();
        ASSERT_TRUE(memory);
        bundle.Pack->Files["CompiledAssets/Input/index.json"] = AsBytes(input);
        ASSERT_NO_FATAL_FAILURE(CheckVector(**dispatcher, std::move(*memory), input));
        auto pack = bundle.Open();
        ASSERT_TRUE(pack);
        pack->Source = ShortReads(AsBytes(input));
        ASSERT_NO_FATAL_FAILURE(CheckVector(**dispatcher, std::move(*pack), input));
        auto file = bundle.Open();
        ASSERT_TRUE(file);
        std::error_code error;
        std::filesystem::create_directories("IoRoot/Input", error);
        ASSERT_FALSE(error);
        std::ofstream stream{"IoRoot/Input/index.json", std::ios::binary};
        stream << input;
        stream.close();
        ASSERT_TRUE(stream);
        auto files = deployment::OpenFiles("IoRoot");
        ASSERT_TRUE(files);
        file->Source = std::move(*files);
        ASSERT_NO_FATAL_FAILURE(CheckVector(**dispatcher, std::move(*file), input));
        EXPECT_EQ((*tasks)->InspectCounts().PendingDelivery, 0U);
    }
    EXPECT_EQ((*dispatcher)->Inspect().ReaderStarts, 15U);
    EXPECT_EQ((*dispatcher)->Inspect().HashStarts, 9U);
    EXPECT_TRUE((*dispatcher)->TryClose());
    EXPECT_TRUE((*tasks)->TryClose());
}
} // namespace
} // namespace pg::asset::test
