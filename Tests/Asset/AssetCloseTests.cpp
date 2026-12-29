#include "AssetFixture.h"
#include "ControlledSource.h"
#include "Fixtures/LoaderProvider.h"
#include "RequestFixture.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetUpdate.h>
#include <Deployment/FileSource.h>
#include <EngineHostTestAccess.h>
#include <HostServiceAccess.h>
#include <ModuleCodePin.h>
#include <ModuleManager.h>
#include <ModuleOperation.h>
#include <ModuleUse.h>
#include <RecordTable.h>
#include <ScopeTestSupport.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <memory>
#include <semaphore>
#include <string_view>
#include <thread>
#include <utility>

namespace pg::asset::test
{
namespace
{
using Ref = AssetRef<Sample>;
using engine::detail::HostResourceAccess;
using pg::test::Event;
using pg::test::Observer;
constexpr auto kBusy = std::unexpected(MakeAssetError(AssetError::kBusy));
const auto kReentrant = std::unexpected(task::MakeTaskError(task::TaskError::kReentrant));

bool Has(const DrainReport& report, ProductId id, DrainHolder holder, std::uint64_t bytes)
{
    return std::ranges::any_of(report.Blockers,
                               [&](const auto& item)
                               {
                                   return item.Id == id && item.Provider == kLoaderProviderId &&
                                          item.Holder == holder && item.Count == 1 && item.Bytes == bytes;
                               });
}

struct AssetClose : RequestFixture
{
    void CheckEmpty()
    {
        const auto stats = Manager->Inspect();
        EXPECT_EQ(stats.ResidentBytes, 0U);
        EXPECT_EQ(stats.ReservedBytes, 0U);
        EXPECT_EQ(stats.InFlight, 0U);
        EXPECT_EQ(stats.External, 0U);
        EXPECT_EQ(stats.Dependencies, 0U);
        EXPECT_EQ(stats.Borrows, 0U);
        EXPECT_EQ(stats.Requests, 0U);
        EXPECT_EQ(stats.Retiring, 0U);
        const auto tasks = Tasks->InspectCounts();
        EXPECT_EQ(tasks.Queued + tasks.Running + tasks.PendingDelivery + tasks.Destroying, 0U);
    }
    void Unload()
    {
        auto& modules = *engine::detail::EngineHostTestAccess::Manager(Host);
        const auto owner = HostResourceAccess::Find(Host, kLoaderProviderId);
        ASSERT_TRUE(owner);
        module::ModuleOperationReport report;
        ASSERT_TRUE(modules.BeginUnload(*owner, report));
        ASSERT_TRUE(modules.TryFinishUnload(*owner, report));
        EXPECT_FALSE(HostResourceAccess::TryPin(Host, kLoaderProviderId));
    }
    template <class Retry>
    bool RetryUntilDone(Retry retry)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        for (auto result = retry(); !result; result = retry())
        {
            if (result != kBusy || std::chrono::steady_clock::now() >= end)
            {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }
};

TEST_F(AssetClose, WorldLeavesFirst)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    const auto preview = Manager->OpenClient();
    ASSERT_TRUE(preview);
    unsigned closedWorldNotifications{};
    auto world = Ref(Main).LoadAsync(*Manager,
                                     {
                                         .Client = Client,
                                         .Priority = task::Priority::kCritical,
                                         .Completion = [&] noexcept { ++closedWorldNotifications; },
                                     });
    ASSERT_TRUE(world && Manager->Pump(0));
    auto other = Ref(Main).LoadAsync(*Manager, {.Client = *preview, .Priority = task::Priority::kLow});
    ASSERT_TRUE(other && Manager->CloseClient(Client));
    EXPECT_FALSE(world->IsActive());
    EXPECT_FALSE(Ref(Main).LoadAsync(*Manager, {.Client = Client}));
    EXPECT_EQ(detail::RecordTable::Of(*Manager).Inspect(One).EffectivePriority, task::Priority::kLow);
    ASSERT_TRUE(Wait(*other));
    auto transferred = other->Get<Sample>();
    ASSERT_TRUE(transferred && Manager->CloseClient(*preview));
    const bool previewResultStillUsable = transferred->Borrow() && transferred->Borrow()->Get()->Bytes == 4U;
    EXPECT_EQ(closedWorldNotifications, 0U);
    EXPECT_TRUE(previewResultStillUsable);
    EXPECT_EQ(Manager->Inspect().Requests, 0U);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 2U);
    *transferred = {};
    DrainReport report;
    EXPECT_TRUE(Manager->DrainLoader(kLoaderProviderId, report));
    EXPECT_EQ(Observer().Count(Event::kDeleterDestroy), 2U);
    CheckEmpty();
    Unload();
}

TEST_F(AssetClose, ProviderUnload)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto result = Ref(Three).LoadSynchronous(*Manager);
    ASSERT_TRUE(result);
    auto borrow = result->Borrow();
    ASSERT_TRUE(borrow);
    const auto hostThread = std::this_thread::get_id();
    bool destroyedOnHost{};
    *borrow->Get()->OnDestroy = [&]
    {
        destroyedOnHost = std::this_thread::get_id() == hostThread;
        DrainReport nested;
        EXPECT_EQ(Manager->TryClose(nested), kReentrant);
        EXPECT_EQ(Manager->DrainLoader(kLoaderProviderId, nested), kReentrant);
    };
    auto use = Host.AcquireModuleUse(kLoaderProviderId);
    auto pin = HostResourceAccess::TryPin(Host, kLoaderProviderId);
    ASSERT_TRUE(use && pin);
    auto capture = std::make_shared<int>(0);
    const std::weak_ptr<int> alive = capture;
    auto notice = Ref(Three).LoadAsync(*Manager,
                                       {
                                           .Client = Client,
                                           .Protection = {std::move(*use), std::move(*pin)},
                                           .Completion =
                                               [held = std::move(capture)] noexcept
                                           {
                                               (void)held;
                                               ADD_FAILURE();
                                           },
                                       });
    ASSERT_TRUE(notice && Manager->Pump(0) && notice->IsComplete());
    const auto weak = result->Weak();
    EXPECT_FALSE(alive.expired());
    DrainReport report;
    ASSERT_EQ(Manager->DrainLoader(kLoaderProviderId, report), kBusy);
    EXPECT_TRUE(alive.expired());
    EXPECT_TRUE(Has(report, Three, DrainHolder::kExternal, sizeof(Sample)));
    EXPECT_TRUE(Has(report, Three, DrainHolder::kRequest, sizeof(Sample)));
    EXPECT_FALSE(result->Share());
    EXPECT_FALSE(result->Borrow());
    EXPECT_FALSE(weak.Lock());
    EXPECT_FALSE(notice->Get<Sample>());
    EXPECT_FALSE(Ref(Three).Get(*Manager));
    EXPECT_FALSE(Ref(Three).LoadSynchronous(*Manager));
    EXPECT_FALSE(Ref(Three).LoadAsync(*Manager, {.Client = Client}));
    EXPECT_FALSE(Loaders->Resolve(*Source->FindProduct(Three)));
    notice->Release();
    *result = {};
    const bool busyWithBorrow = Manager->DrainLoader(kLoaderProviderId, report) == kBusy &&
                                Has(report, Three, DrainHolder::kBorrow, sizeof(Sample));
    EXPECT_TRUE(busyWithBorrow);
    std::jthread([&] { *borrow = {}; }).join();
    EXPECT_EQ(Observer().Count(Event::kDeleterDestroy), 0U);
    const bool retrySucceeded = Manager->DrainLoader(kLoaderProviderId, report).has_value();
    EXPECT_TRUE(retrySucceeded);
    EXPECT_TRUE(report.Blockers.empty());
    CheckEmpty();
    ASSERT_NO_FATAL_FAILURE(Unload());
    const auto destructions = Observer().Count(Event::kDeleterDestroy);
    EXPECT_EQ(destructions, 1U);
    EXPECT_TRUE(destroyedOnHost);
    const auto events = Observer().Events();
    const auto lastDestructor = std::ranges::find(events, Event::kDeleterDestroy);
#ifdef PG_LOADER_PROVIDER_PATH
    const auto codeReleased = std::ranges::find(events, Event::kNativeUnload);
#else
    const auto codeReleased = std::ranges::find(events, Event::kProviderDestroy);
#endif
    ASSERT_NE(codeReleased, events.end());
    EXPECT_LT(lastDestructor, codeReleased);
}

TEST_F(AssetClose, NotificationOwnerWithoutResolvedLoader)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    const Ref missing({.Asset = Main.Asset, .SubId = 44});
    const std::array specs{
        LoadSpec{.Id = missing.GetProductId(), .Kind = "Sample"},
        LoadSpec{.Id = {.Asset = Main.Asset, .SubId = 45}, .Kind = "Sample"},
    };
    unsigned calls{};
    unsigned unrelated{};
    const auto capture = std::make_shared<int>(0);
    const auto options = [&](bool keepUse, bool keepPin)
    {
        auto use = Host.AcquireModuleUse(kLoaderProviderId);
        auto pin = HostResourceAccess::TryPin(Host, kLoaderProviderId);
        EXPECT_TRUE(use && pin);
        if (!use || !pin)
        {
            return LoadOptions{.Client = Client};
        }
        if (!keepUse)
        {
            use->Release();
        }
        if (!keepPin)
        {
            pin->Release();
        }
        return LoadOptions{
            .Client = Client,
            .Protection = {std::move(*use), std::move(*pin)},
            .Completion =
                [&, held = capture] noexcept
            {
                (void)held;
                ++calls;
            },
        };
    };
    auto ready = missing.LoadAsync(*Manager, options(true, true));
    ASSERT_TRUE(ready && Manager->Pump(0) && ready->IsComplete());
    auto pending = Manager->LoadBatch(specs, BatchPolicy::kAllowPartial, options(false, true));
    const auto access = HostResourceAccess::Acquire<LoaderOps>(
        Host, {.Scope = Host.HostScope(), .Owner = kLoaderProviderId, .Declaration = kLoaderFactory});
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto borrowed =
        missing.LoadAsync(*Manager,
                          {
                              .Client = Client,
                              .Protection = {module::ModuleUse(), module::ModuleCodePin(), std::move(*borrow)},
                              .Completion = [&] noexcept { ++calls; },
                          });
    const auto independent =
        missing.LoadAsync(*Manager, {.Client = Client, .Completion = [&] noexcept { ++unrelated; }});
    ASSERT_TRUE(pending && borrowed && independent);
    EXPECT_EQ(capture.use_count(), 3);
    DrainReport report;
    ASSERT_TRUE(Manager->DrainLoader(kLoaderProviderId, report));
    EXPECT_TRUE(report.Blockers.empty());
    EXPECT_EQ(capture.use_count(), 1);
    EXPECT_TRUE(ready->IsActive() && pending->IsActive());
    EXPECT_EQ(ready->InspectItem(0)->Failure, MakeAssetError(AssetError::kUnknownProduct));
    // 仍未申请 Module 卸载，此时宿主还可以签发保护。管理器须独立拒绝新通知。
    EXPECT_EQ(missing.LoadAsync(*Manager, options(true, true)), std::unexpected(MakeAssetError(AssetError::kClosed)));
    EXPECT_EQ(Manager->LoadBatch(specs, options(true, false)), std::unexpected(MakeAssetError(AssetError::kClosed)));
    EXPECT_EQ(capture.use_count(), 1);
    ASSERT_NO_FATAL_FAILURE(Unload());
    EXPECT_EQ(Manager->Pump(16), 1U);
    EXPECT_TRUE(borrowed->IsComplete());
    EXPECT_EQ(calls, 0U);
    EXPECT_EQ(unrelated, 1U);
    ASSERT_TRUE(pending->IsComplete());
    for (std::size_t i = 0; i < specs.size(); ++i)
    {
        EXPECT_EQ(pending->InspectItem(i)->Failure, MakeAssetError(AssetError::kUnknownProduct));
    }
    CheckEmpty();
}

TEST_F(AssetClose, BusyAndRetry)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    struct Second final : AssetClose
    {
    private:
        void TestBody() override {}
    };
    Second second;
    ASSERT_NO_FATAL_FAILURE(second.StartRequests());
    const Ref ref(Three);
    auto other = ref.LoadSynchronous(*second.Manager);
    auto request = ref.LoadAsync(*Manager,
                                 {
                                     .Client = Client,
                                     .Completion =
                                         [&] noexcept
                                     {
                                         EXPECT_EQ(Manager->BeginClose(), kReentrant);
                                         DrainReport nested;
                                         EXPECT_EQ(Manager->DrainLoader(kLoaderProviderId, nested), kReentrant);
                                     },
                                 });
    ASSERT_TRUE(other && request && Wait(*request));
    auto result = request->Get<Sample>();
    ASSERT_TRUE(result);
    const auto weak = result->Weak();
    const auto live = other->Weak();
    DrainReport report;
    std::jthread(
        [&] { EXPECT_EQ(Manager->BeginClose(), std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread))); })
        .join();
    ASSERT_TRUE(Manager->BeginClose() && Manager->BeginClose());
    EXPECT_FALSE(Manager->OpenClient());
    EXPECT_FALSE(result->Share());
    EXPECT_FALSE(result->Borrow());
    EXPECT_FALSE(weak.Lock());
    EXPECT_FALSE(request->Get<Sample>());
    EXPECT_FALSE(ref.LoadAsync(*Manager, {.Client = Client}));
    EXPECT_FALSE(ref.LoadSynchronous(*Manager));
    EXPECT_FALSE(ref.Get(*Manager));
    *result = {};
    ASSERT_EQ(Manager->TryClose(report), kBusy);
    EXPECT_TRUE(Has(report, Three, DrainHolder::kRequest, sizeof(Sample)));
    EXPECT_TRUE(request->IsActive());
    std::binary_semaphore release{0};
    std::jthread worker(
        [&]
        {
            release.acquire();
            request->Release();
        });
    release.release();
    ASSERT_TRUE(RetryUntilDone([&] { return Manager->TryClose(report); }));
    worker.join();
    EXPECT_TRUE(report.Blockers.empty());
    EXPECT_TRUE(Manager->BeginClose() && Manager->TryClose(report));
    CheckEmpty();
    Unload();
    EXPECT_TRUE(live.Lock() && ref.Get(*second.Manager) && other->Borrow());
    EXPECT_FALSE(weak.Lock());
    *other = {};
    ASSERT_TRUE(second.Manager->TryClose(report));
    second.CheckEmpty();
    EXPECT_TRUE(Tasks->CheckHostProgress());
}

TEST_F(AssetClose, QueuedAndExecuting)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    struct Pause
    {
        std::binary_semaphore Entered{0};
        std::binary_semaphore Resume{0};
    } pause;
    Observer().ConfigureSharedFixture({
        .LoaderContext = &pause,
        .LoaderEvent =
            [](void* context, Event event) noexcept
        {
            if (event == Event::kDecodeAllocate)
            {
                auto& gate = *static_cast<Pause*>(context);
                gate.Entered.release();
                EXPECT_TRUE(gate.Resume.try_acquire_for(std::chrono::seconds{5}));
            }
        },
    });
    auto running = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    const auto entered = running && Until([&] { return pause.Entered.try_acquire(); });
    Observer().ConfigureSharedFixture({});
    if (!entered)
    {
        pause.Resume.release();
        Manager.reset();
        FAIL();
    }
    auto queued = Ref(One).LoadAsync(*Manager, {.Client = Client, .Completion = [] noexcept { ADD_FAILURE(); }});
    DrainReport report;
    EXPECT_EQ(Manager->DrainLoader(kLoaderProviderId, report), kBusy);
    EXPECT_TRUE(Has(report, Three, DrainHolder::kDecode, sizeof(Sample) + sizeof(std::size_t)));
    EXPECT_TRUE(queued && queued->IsComplete() &&
                queued->InspectItem(0)->Failure == MakeAssetError(AssetError::kCancelled));
    EXPECT_TRUE(running->IsComplete());
    auto& modules = *engine::detail::EngineHostTestAccess::Manager(Host);
    const auto owner = HostResourceAccess::Find(Host, kLoaderProviderId);
    module::ModuleOperationReport operation;
    EXPECT_TRUE(owner && !modules.BeginUnload(*owner, operation));
    pause.Resume.release();
    ASSERT_TRUE(RetryUntilDone([&] { return Manager->DrainLoader(kLoaderProviderId, report); }));
    EXPECT_EQ(Observer().Count(Event::kFinalizeAllocate), 0U);
    CheckEmpty();
    Unload();
}

TEST_F(AssetClose, RetiredDependencyAndPendingUpdate)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto held = Ref(Main).LoadSynchronous(*Manager);
    ASSERT_TRUE(held);
    auto old = held->Borrow();
    ASSERT_TRUE(old);
    const auto next = Source->WithRecipeDigests("Sample", {{Main, 1}, {One, 1}, {Three, 1}});
    ASSERT_TRUE(next);
    auto update = Manager->PrepareUpdate(*next, UpdateReason::kRefresh);
    ASSERT_TRUE(update && Manager->CommitUpdate(*update));
    const auto stats = Manager->Inspect();
    EXPECT_EQ(stats.Categories.at("Others"), 4 * sizeof(Sample));
    EXPECT_EQ(stats.Holders.size(), 4U);
    EXPECT_EQ(std::ranges::count_if(stats.Holders,
                                    [&](const auto& holder) { return holder.Id == One && holder.Dependencies == 1U; }),
              2);
    struct Listener final : UpdateParticipant
    {
        unsigned Aborts{};
        Status Prepare(UpdateReason /*reason*/, const PreparedPayload& /*candidate*/) noexcept override { return {}; }
        void Abort() noexcept override { ++Aborts; }
        void Commit() noexcept override { ADD_FAILURE(); }
        Status Notify() noexcept override
        {
            ADD_FAILURE();
            return {};
        }
    };
    const auto listener = std::make_shared<Listener>();
    ASSERT_TRUE(Manager->AddUpdateParticipant(Main, listener));
    const auto pending = Manager->PrepareUpdate(*Source, UpdateReason::kRollback);
    ASSERT_TRUE(pending);
    *held = {};
    ASSERT_TRUE(Manager->BeginClose());
    EXPECT_EQ(listener->Aborts, 1U);
    EXPECT_FALSE(Manager->CommitUpdate(*pending));
    DrainReport report;
    ASSERT_EQ(Manager->TryClose(report), kBusy);
    EXPECT_TRUE(Has(report, Main, DrainHolder::kBorrow, sizeof(Sample)));
    EXPECT_TRUE(Has(report, One, DrainHolder::kDependency, sizeof(Sample)));
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    std::jthread([&] { *old = {}; }).join();
    ASSERT_TRUE(Manager->TryClose(report));
    CheckEmpty();
    Unload();
}

TEST_F(AssetClose, BlockedReader)
{
    ControlledSource backend;
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [&](auto& view)
        {
            view.Source = deployment::Source{[state = backend.State](std::string_view name, std::uint64_t limit)
                                             { return state->Receive(name, limit); }};
        }));
    auto request = Ref(Three).LoadAsync(*Manager, {.Client = Client, .Completion = [] noexcept { ADD_FAILURE(); }});
    ASSERT_TRUE(request && Manager->Pump(1) && backend.Arrived(1));
    DrainReport report;
    EXPECT_EQ(Manager->TryClose(report), kBusy);
    EXPECT_TRUE(Has(report, Three, DrainHolder::kBlock, 5U));
    EXPECT_TRUE(request->IsComplete());
    EXPECT_EQ(request->InspectItem(0)->Failure, MakeAssetError(AssetError::kCancelled));
    backend.Release(0, AsBytes("three"));
    ASSERT_TRUE(RetryUntilDone([&] { return Manager->TryClose(report); }));
    CheckEmpty();
    Unload();
}

TEST_F(AssetClose, DestructorRejectsReentry)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto result = Ref(One).LoadSynchronous(*Manager);
    ASSERT_TRUE(result);
    auto borrow = result->Borrow();
    ASSERT_TRUE(borrow);
    *borrow->Get()->OnDestroy = [manager = Manager.get()]
    {
        DrainReport report;
        EXPECT_EQ(manager->TryClose(report), kReentrant);
    };
    *borrow = {};
    *result = {};
    Manager.reset();
    EXPECT_EQ(Observer().Count(Event::kDeleterDestroy), 1U);
    Unload();
}
} // namespace
} // namespace pg::asset::test
