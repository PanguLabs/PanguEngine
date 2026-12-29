#include "Fixtures/LoaderProvider.h"
#include "RequestFixture.h"
#include <AssetError.h>
#include <AssetLoadHandle.h>
#include <AssetRef.h>
#include <RecordTable.h>
#include <Result.h>
#include <ScopeTestSupport.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <chrono>
#include <expected>
#include <functional>
#include <gtest/gtest.h>
#include <semaphore>
#include <stop_token>
#include <thread>

namespace pg::asset::test
{
namespace
{
using AssetSync = RequestFixture;
using Ref = AssetRef<Sample>;
using pg::test::Event;
using pg::test::Observer;

TEST_F(AssetSync, SingleWorkerTakeover)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    unsigned unrelatedNotifications{};
    const auto unrelated = Tasks->Submit({
        .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
        .Completion = [&](task::TaskOutcome) noexcept { ++unrelatedNotifications; },
    });
    ASSERT_TRUE(unrelated);
    ASSERT_TRUE(Tasks->Wait(unrelated->Ticket(), std::chrono::steady_clock::time_point::max()));
    // Sample 的 Main 和 One 分别扮演材质与必需纹理。预加载先占用这两份读取。
    const Ref material(Main);
    auto preload = material.LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kBackground});
    auto texture = Ref(One).LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kLow});
    auto other =
        Ref(Three).LoadAsync(*Manager, {.Client = Client, .Completion = [&] noexcept { ++unrelatedNotifications; }});
    ASSERT_TRUE(preload && texture && other && Manager->Pump(0));
    const auto& table = detail::RecordTable::Of(*Manager);
    const auto original = texture->InspectItem(0)->Attempt;
    bool joined{};
    std::function<void()> takeover = [&]
    {
        if (joined)
        {
            return;
        }
        joined = true;
        EXPECT_EQ(table.Inspect(Main).EffectivePriority, task::Priority::kCritical);
        const auto previousPriority = table.Inspect(One).EffectivePriority;
        EXPECT_EQ(previousPriority, task::Priority::kCritical);
        std::thread([&] { EXPECT_TRUE(preload->Cancel()); }).join();
        EXPECT_EQ(material.LoadSynchronous(*Manager), std::unexpected(MakeAssetError(AssetError::kDependencyCycle)));
        const auto priorityAfterCycle = table.Inspect(One).EffectivePriority;
        EXPECT_EQ(priorityAfterCycle, previousPriority);
    };
    Observer().ConfigureSharedFixture({
        .LoaderContext = &takeover,
        .LoaderEvent =
            [](void* context, Event event) noexcept
        {
            if (event == Event::kFinalizeAllocate)
            {
                (*static_cast<std::function<void()>*>(context))();
            }
        },
    });
    const auto loaded = material.LoadSynchronous(*Manager);
    Observer().ConfigureSharedFixture({});
    ASSERT_TRUE(loaded && joined);
    EXPECT_EQ(unrelatedNotifications, 0U);
    EXPECT_EQ(other->InspectItem(0)->Stage, LoadStage::kRead);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 2U);
    EXPECT_TRUE(texture->Get<Sample>());
    EXPECT_EQ(texture->InspectItem(0)->Attempt, original);
    EXPECT_EQ(Tasks->PumpCompletions(1), 1U);
    ASSERT_TRUE(Wait(*preload) && Wait(*other));
    EXPECT_EQ(preload->InspectItem(0)->Stage, LoadStage::kCancelled);
    EXPECT_EQ(unrelatedNotifications, 2U);
    const auto textureReads = Files.Pack->Reads.at("CompiledAssets/Products/one");
    EXPECT_EQ(textureReads, 1U);
}

TEST_F(AssetSync, FullTaskQueue)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    unsigned callbacks{};
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto task = Tasks->Submit({
            .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
            .Completion = [&](task::TaskOutcome) noexcept { ++callbacks; },
        });
        ASSERT_TRUE(task && Tasks->Wait(task->Ticket(), std::chrono::steady_clock::time_point::max()));
    }
    auto queued = Ref(Main).LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kLow});
    ASSERT_TRUE(queued && Manager->Pump(0));
    EXPECT_EQ(Ref(Main).LoadSynchronous(*Manager),
              std::unexpected(task::MakeTaskError(task::TaskError::kCapacityExhausted)));
    EXPECT_FALSE(queued->IsComplete());
    const auto& table = detail::RecordTable::Of(*Manager);
    EXPECT_EQ(table.Inspect(Main).EffectivePriority, task::Priority::kLow);
    EXPECT_EQ(table.Inspect(One).EffectivePriority, task::Priority::kLow);
    EXPECT_EQ(callbacks, 0U);
    EXPECT_EQ(Tasks->PumpCompletions(3), 2U);
    EXPECT_EQ(callbacks, 2U);
    ASSERT_TRUE(Wait(*queued) && queued->Get<Sample>());
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 1U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetSync, QueuedDigestWithBlockedWorker)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    std::binary_semaphore entered{0};
    std::binary_semaphore resume{0};
    unsigned callbacks{};
    const auto unrelated = Tasks->Submit({
        .Work = [&](const std::stop_token&) noexcept -> Status
        {
            entered.release();
            EXPECT_TRUE(resume.try_acquire_for(std::chrono::seconds{5}));
            return {};
        },
        .Completion = [&](task::TaskOutcome) noexcept { ++callbacks; },
    });
    ASSERT_TRUE(unrelated);
    EXPECT_TRUE(entered.try_acquire_for(std::chrono::seconds{5}));
    auto material = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    const bool full = material && Until([&] { return Tasks->InspectCounts().Queued == 1; });
    const auto result = Ref(Main).LoadSynchronous(*Manager);
    resume.release();
    ASSERT_TRUE(Tasks->Wait(unrelated->Ticket(), std::chrono::steady_clock::time_point::max()));
    EXPECT_EQ(callbacks, 0U);
    EXPECT_EQ(Tasks->PumpCompletions(2), 1U);
    ASSERT_TRUE(full && result && material->Get<Sample>());
    EXPECT_EQ(callbacks, 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/main"), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 1U);
}

TEST_F(AssetSync, WrongThreadAndReentrantHit)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    const Ref ref(One);
    ASSERT_TRUE(ref.LoadSynchronous(*Manager));
    std::thread(
        [&]
        {
            EXPECT_EQ(ref.LoadSynchronous(*Manager),
                      std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread)));
        })
        .join();
    unsigned callbacks{};
    auto background = Ref(Main).LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kLow});
    const auto hit = ref.LoadAsync(*Manager,
                                   {
                                       .Client = Client,
                                       .Completion =
                                           [&] noexcept
                                       {
                                           ++callbacks;
                                           EXPECT_EQ(Ref(Main).LoadSynchronous(*Manager),
                                                     std::unexpected(task::MakeTaskError(task::TaskError::kReentrant)));
                                       },
                                   });
    ASSERT_TRUE(background && hit && ref.LoadSynchronous(*Manager));
    EXPECT_EQ(callbacks, 0U);
    ASSERT_TRUE(Manager->Pump(1));
    EXPECT_EQ(callbacks, 1U);
    EXPECT_EQ(detail::RecordTable::Of(*Manager).Inspect(Main).EffectivePriority, task::Priority::kLow);
    ASSERT_TRUE(Wait(*background) && background->Get<Sample>());
}
} // namespace
} // namespace pg::asset::test
