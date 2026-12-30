#include "AssetFixture.h"
#include "ControlledSource.h"
#include "Fixtures/LoaderProvider.h"
#include "RequestFixture.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/FileSource.h>
#include <RecordTable.h>
#include <Result.h>
#include <ScopeTestSupport.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <semaphore>
#include <stop_token>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

namespace pg::asset
{
template <>
struct AssetType<int>
{
    static constexpr std::string_view kKind = "Other";
};

namespace test
{
namespace
{
using Ref = AssetRef<Sample>;
using pg::test::Event;
using pg::test::Observer;
static_assert(!std::is_copy_constructible_v<AssetLoadHandle> && !std::is_copy_assignable_v<AssetLoadHandle>);
static_assert(std::is_nothrow_move_constructible_v<AssetLoadHandle> &&
              std::is_nothrow_move_assignable_v<AssetLoadHandle>);

struct AssetRequest : RequestFixture
{
    void CheckFinalizeHandoffs(bool gap);
};

TEST_F(AssetRequest, ColdHardClosureExceedsReadCapacity)
{
    // 根和 256 个不同的 Hard 子项都需要冷读。每次推进只在展开前领取已完成的 IO。
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            auto& products = view.Index.Products;
            auto& edges = products.at(kMainKey).Product.Dependencies;
            auto edge = edges.front();
            edges.clear();
            const deployment::ProductKey seed{.Asset = kMainKey.Asset, .SubId = 3};
            const auto block = view.Index.Blocks.at({.Owner = seed, .Kind = deployment::BlockKind::kMain});
            for (std::uint32_t id = 4; id < 260; ++id)
            {
                edge.Id.SubId = id;
                edges.push_back(edge);
                auto product = products.at(seed);
                product.Product.Id = edge.Id;
                products.emplace(edge.Id, std::move(product));
                view.Index.Blocks.emplace(deployment::BlockKey{.Owner = edge.Id, .Kind = deployment::BlockKind::kMain},
                                          block);
            }
        },
        65536));
    const auto request = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Manager->Pump(0));
    ASSERT_TRUE(request->IsComplete());
    const auto report = request->InspectItem(0);
    ASSERT_TRUE(report);
    EXPECT_EQ(report->Stage, LoadStage::kRead);
    EXPECT_EQ(report->Failure, MakeAssetError(AssetError::kCapacityExhausted));
    EXPECT_FALSE(Manager->Retry(*report, {.Client = Client}));
    ASSERT_TRUE(Until([&] { return Manager->Inspect().ReservedBytes == 0; }));
    EXPECT_EQ(Manager->Inspect().InFlight, 0U);
    EXPECT_EQ(Manager->Inspect().Requests, 0U);
    // 释放同组已经撤销的 256 个读取槽，仍然无法容纳 257 个冷项。
    EXPECT_FALSE(Manager->ShouldRefreshFailure(*report));
    const auto held = Ref({.Asset = Main.Asset, .SubId = 4}).LoadSynchronous(*Manager);
    ASSERT_TRUE(held);
    EXPECT_TRUE(Manager->ShouldRefreshFailure(*report));
    const auto resumed = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(resumed && Wait(*resumed));
    EXPECT_TRUE(resumed->Get<Sample>());
}

TEST_F(AssetRequest, ThreeConsumers)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto second = Manager->OpenClient();
    auto preview = Manager->OpenClient();
    ASSERT_TRUE(second && preview);
    unsigned notices{};
    const auto notify = [&] noexcept { ++notices; };
    Ref material(Main);
    auto first = material.LoadAsync(*Manager, {.Client = Client, .Completion = notify});
    ASSERT_TRUE(first);
    ASSERT_TRUE(Manager->Pump(1));
    AssetLoadHandle world;
    std::thread(
        [&]
        {
            auto issued = material.LoadAsync(*Manager, {.Client = *second, .Completion = notify});
            ASSERT_TRUE(issued);
            world = std::move(*issued);
            EXPECT_EQ(Manager->Pump(1), std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread)));
        })
        .join();
    auto tool = material.LoadAsync(*Manager, {.Client = *preview, .Completion = notify});
    ASSERT_TRUE(tool);
    material.Reset();
    EXPECT_EQ(notices, 0U);
    ASSERT_TRUE(Manager->CloseClient(Client));
    EXPECT_FALSE(first->IsActive());
    ASSERT_TRUE(Wait(world) && Wait(*tool));
    EXPECT_EQ(notices, 2U);
    EXPECT_TRUE(world.IsActive() && tool->IsActive());
    EXPECT_EQ(Manager->Inspect().Requests, 2U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/main"), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 1U);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 2U);
    EXPECT_EQ(detail::RecordTable::Of(*Manager).Inspect(One).Dependencies, 1U);
    EXPECT_FALSE(world.Get<int>());
    auto a = world.Get<Sample>();
    auto b = world.Get<Sample>();
    ASSERT_TRUE(a && b);
    EXPECT_FALSE(world.Cancel());
    world.Release();
    tool->Release();
    EXPECT_EQ(Manager->Inspect().Requests, 0U);
    EXPECT_EQ(Manager->Inspect().External, 2U);
    ASSERT_TRUE(a->Borrow() && b->Borrow());
}

TEST_F(AssetRequest, CancelAndRetry)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto queued = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(queued);
    ASSERT_TRUE(queued->Cancel());
    ASSERT_TRUE(Wait(*queued));
    EXPECT_FALSE(queued->Get<Sample>());
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Products/three"], 0U);
    Files.Pack->Files["CompiledAssets/Products/three"] = AsBytes("wrong");
    auto failed = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    auto other = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(failed && other && Wait(*failed) && Wait(*other));
    auto report = failed->InspectItem(0);
    ASSERT_TRUE(report && report->Failure);
    EXPECT_EQ(report->Failure, MakeAssetError(AssetError::kReadFailed));
    EXPECT_EQ(report->Attempt, other->InspectItem(0)->Attempt);
    Files.Pack->Files["CompiledAssets/Products/three"] = AsBytes("three");
    auto cached = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(cached && Wait(*cached));
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
    auto retry = Manager->Retry(*report, {.Client = Client});
    ASSERT_TRUE(retry && Wait(*retry));
    EXPECT_TRUE(retry->Get<Sample>());
    EXPECT_GT(retry->InspectItem(0)->Attempt, report->Attempt);
    EXPECT_FALSE(Manager->Retry(*report, {.Client = Client}));
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 2U);
}

TEST_F(AssetRequest, MixedEdges)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto request = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Wait(*request));
    auto report = request->InspectItem(0);
    ASSERT_TRUE(report && !report->Failure);
    ASSERT_EQ(report->Fields.size(), 4U);
    EXPECT_EQ(report->Fields.at(0).Load, LoadPolicy::kHard);
    EXPECT_EQ(report->Fields.at(1).Load, LoadPolicy::kSoft);
    EXPECT_EQ(report->Fields.at(1).Ordinal, 1U);
    EXPECT_EQ(report->Fields.at(2).Ordinal, 2U);
    EXPECT_EQ(Manager->Inspect().Dependencies, 1U);
    EXPECT_EQ(Manager->Inspect().ResidentBytes, sizeof(Sample) * 2);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}
TEST_F(AssetRequest, HitCallbackCanReleaseAndSubmit)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto original = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(original && Wait(*original));
    original->Release();
    unsigned calls{};
    AssetLoadHandle hit;
    AssetLoadHandle submitted;
    auto result = Ref(Three).LoadAsync(
        *Manager,
        {
            .Client = Client,
            .Completion =
                [&] noexcept
            {
                EXPECT_TRUE(hit.Get<Sample>());
                hit.Release();
                ++calls;
                EXPECT_FALSE(Manager->Pump(1));
                auto next = Ref(Three).LoadAsync(*Manager, {.Client = Client, .Completion = [&] noexcept { ++calls; }});
                ASSERT_TRUE(next);
                submitted = std::move(*next);
            },
        });
    ASSERT_TRUE(result);
    hit = std::move(*result);
    EXPECT_EQ(calls, 0U);
    EXPECT_FALSE(hit.IsComplete());
    EXPECT_EQ(Manager->Pump(1), 1U);
    EXPECT_EQ(calls, 1U);
    EXPECT_TRUE(submitted.IsActive());
    ASSERT_TRUE(Manager->Pump(0));
    EXPECT_TRUE(submitted.IsComplete());
    submitted.Release();
    ASSERT_TRUE(Manager->Pump(1));
    EXPECT_EQ(calls, 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
}

TEST_F(AssetRequest, DecodeFailureIsSticky)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    Observer().ConfigureSharedFixture({.FailDecode = true});
    auto a = Ref(One).LoadAsync(*Manager, {.Client = Client});
    auto b = Ref(One).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(a && b && Wait(*a) && Wait(*b));
    auto report = b->InspectItem(0);
    ASSERT_TRUE(report && report->Failure);
    EXPECT_EQ(report->Stage, LoadStage::kDecode);
    EXPECT_EQ(a->InspectItem(0)->Attempt, report->Attempt);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    Observer().ConfigureSharedFixture({});
    for (int count = 0; count < 4; ++count)
    {
        auto cached = Ref(One).LoadAsync(*Manager, {.Client = Client});
        ASSERT_TRUE(cached && Wait(*cached));
        EXPECT_EQ(cached->InspectItem(0)->Attempt, report->Attempt);
    }
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 1U);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 1U);
    auto stale = *report;
    ++stale.Batch;
    EXPECT_FALSE(Manager->Retry(stale, {.Client = Client}));
    auto retry = Manager->Retry(*report, {.Client = Client});
    ASSERT_TRUE(retry && Wait(*retry));
    EXPECT_TRUE(retry->Get<Sample>());
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 2U);
}

TEST_F(AssetRequest, FieldChainAndKinds)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            auto& products = view.Index.Products;
            auto edge = products.at(kMainKey).Product.Dependencies.front();
            edge.Id.SubId = 3;
            products.at({.Asset = kMainKey.Asset, .SubId = 1}).Product.Dependencies.push_back(edge);
            products.at({.Asset = kMainKey.Asset, .SubId = 3}).Product.Encoding = "Absent";
        }));
    auto request = Manager->LoadAsync({.Id = Main, .Kind = "Sample", .Origin = "origin.scene/1020/2001/Material"},
                                      {.Client = Client});
    ASSERT_TRUE(request);
    ASSERT_TRUE(Manager->Pump(4));
    auto report = request->InspectItem(0);
    ASSERT_TRUE(report && report->Failure);
    EXPECT_EQ(report->Failure, MakeAssetError(AssetError::kMissingLoader));
    EXPECT_EQ(report->Requested.Origin, "origin.scene/1020/2001/Material");
    EXPECT_EQ(report->Id, Three);
    EXPECT_EQ(report->Domain, 17U);
    EXPECT_NE(report->Batch, 0U);
    EXPECT_NE(report->Generation, 0U);
    EXPECT_TRUE(report->Member.ends_with("Products/three"));
    ASSERT_EQ(report->Chain.size(), 2U);
    EXPECT_EQ(report->Chain.front().Parent, Main);
    EXPECT_EQ(report->Chain.front().Fields.size(), 3U);
    EXPECT_EQ(report->Chain.back().Parent, One);
    ASSERT_FALSE(report->Chain.back().Fields.empty());
    EXPECT_EQ(report->Chain.back().Fields.front().Id, Three);
    auto missing = Ref(Source->FindProduct(Main)->Dependencies.back().Id).LoadAsync(*Manager, {.Client = Client});
    auto unknown = Ref({.Asset = Main.Asset, .SubId = 2}).LoadAsync(*Manager, {.Client = Client});
    auto wrong = AssetRef<int>(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(missing && unknown && wrong && Wait(*missing) && Wait(*unknown) && Wait(*wrong));
    EXPECT_EQ(missing->InspectItem(0)->Failure, MakeAssetError(AssetError::kNotInstalled));
    EXPECT_EQ(unknown->InspectItem(0)->Failure, MakeAssetError(AssetError::kUnknownProduct));
    EXPECT_EQ(wrong->InspectItem(0)->Failure, MakeAssetError(AssetError::kTypeMismatch));
    EXPECT_EQ(wrong->InspectItem(0)->ExpectedKind, "Other");
    EXPECT_EQ(wrong->InspectItem(0)->ActualKind, "Sample");
}

TEST_F(AssetRequest, MixedCycleAndSelf)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            auto& products = view.Index.Products;
            auto& edges = products.at(kMainKey).Product.Dependencies;
            const auto hard = edges.front();
            edges.push_back(hard);
            auto soft = edges.at(1);
            auto& child = products.at(hard.Id).Product.Dependencies;
            child.push_back(soft);
            soft.Id = kMainKey;
            child.push_back(soft);
            soft.Id.SubId = 3;
            child.push_back(soft);
        }));
    auto request = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Wait(*request));
    ASSERT_TRUE(request->Get<Sample>());
    EXPECT_EQ(Manager->Inspect().Dependencies, 1U);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 2U);
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Products/three"], 0U);
}

TEST_F(AssetRequest, UndeclaredEdge)
{
    ASSERT_NO_FATAL_FAILURE(
        StartRequests([](auto& view)
                      { view.Index.Products.at({.Asset = kMainKey.Asset, .SubId = 3}).Product.Tags = {"ExtraHard"}; }));
    auto request = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Wait(*request));
    EXPECT_EQ(request->InspectItem(0)->Failure, MakeAssetError(AssetError::kUndeclaredDependency));
    EXPECT_EQ(Manager->Inspect().Dependencies, 0U);
}

TEST_F(AssetRequest, ReadCancelAndResubmit)
{
    ControlledSource backend;
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [&](auto& view)
        {
            view.Source = deployment::Source{[state = backend.State](std::string_view name, std::uint64_t limit)
                                             { return state->Receive(name, limit); }};
        }));
    auto request = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Manager->Pump(1) && backend.Arrived(1));
    const auto old = request->InspectItem(0)->Attempt;
    request->Release();
    auto fresh = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(fresh && Manager->Pump(1));
    EXPECT_GT(fresh->InspectItem(0)->Attempt, old);
    EXPECT_GT(Manager->Inspect().ReservedBytes, 5U);
    backend.Release(0, AsBytes("three"));
    ASSERT_TRUE(backend.Arrived(2));
    backend.Release(1, AsBytes("three"));
    ASSERT_TRUE(Wait(*fresh));
    ASSERT_TRUE(fresh->Get<Sample>());
    EXPECT_EQ(fresh->InspectItem(0)->Revision, 1U);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 1U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}
TEST_F(AssetRequest, DecodeCancelledWithBudgetHeld)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    struct Pause
    {
        std::binary_semaphore Entered{0};
        std::binary_semaphore Resume{0};
    };
    Pause pause;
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
    auto request = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request);
    const auto entered = Until([&] { return pause.Entered.try_acquire(); });
    Observer().ConfigureSharedFixture({});
    if (!entered)
    {
        pause.Resume.release();
        Manager.reset();
        FAIL();
    }
    const auto reserved = Manager->Inspect().ReservedBytes;
    EXPECT_GT(reserved, 0U);
    EXPECT_TRUE(request->Cancel());
    EXPECT_TRUE(Manager->Pump(1));
    EXPECT_EQ(Manager->Inspect().ReservedBytes, reserved);
    EXPECT_FALSE(Ref(Three).IsValid(*Manager));
    auto fresh = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    EXPECT_TRUE(fresh && Manager->Pump(1));
    EXPECT_GT(Manager->Inspect().ReservedBytes, reserved);
    pause.Resume.release();
    ASSERT_TRUE(fresh && Wait(*fresh));
    EXPECT_TRUE(fresh->Get<Sample>());
    EXPECT_EQ(Observer().Count(Event::kFinalizeAllocate), 1U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
}

TEST_F(AssetRequest, FinalizeReleaseSuppressesPublication)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto request = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request);
    Observer().ConfigureSharedFixture({
        .LoaderContext = &*request,
        .LoaderEvent =
            [](void* context, Event event) noexcept
        {
            if (event == Event::kFinalizeAllocate)
            {
                std::thread([context] { static_cast<AssetLoadHandle*>(context)->Release(); }).join();
            }
        },
    });
    const bool finished = Until([&] { return !request->IsActive(); });
    Observer().ConfigureSharedFixture({});
    ASSERT_TRUE(finished);
    EXPECT_EQ(Manager->Inspect().Ready + Manager->Inspect().Idle, 0U);
    EXPECT_EQ(Manager->Inspect().ReservedBytes, 0U);
    EXPECT_EQ(Observer().Count(Event::kDeleterDestroy), 1U);
    EXPECT_FALSE(Ref(Three).IsValid(*Manager));
}

TEST_F(AssetRequest, NoUnrelatedCallbacks)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    bool delivered{};
    const auto unrelated = Tasks->Submit({
        .Work = [](const std::stop_token&) noexcept -> Status { return {}; },
        .Completion = [&](task::TaskOutcome) noexcept { delivered = true; },
    });
    ASSERT_TRUE(unrelated);
    auto request = Ref(One).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Wait(*request));
    EXPECT_TRUE(request->Get<Sample>());
    EXPECT_FALSE(delivered);
    EXPECT_EQ(Tasks->PumpCompletions(1), 1U);
    EXPECT_TRUE(delivered);
}
TEST_F(AssetRequest, HardCycleRejectedBeforeReading)
{
    ASSERT_NO_FATAL_FAILURE(Start(false, false,
                                  [](auto& view)
                                  {
                                      auto& products = view.Index.Products;
                                      auto edge = products.at(kMainKey).Product.Dependencies.front();
                                      auto& child = products.at(edge.Id).Product;
                                      edge.Id = kMainKey;
                                      child.Dependencies.push_back(edge);
                                  }));
    const auto manager = AssetManager::Create({
        .Source = *Source,
        .Domain = 17,
        .Limits = {.Resident = 1024, .Soft = {}},
        .Loaders = Loaders,
        .Scheduler = *Tasks,
        .Types = {AssetTypeRegistration::For<Sample>()},
    });
    EXPECT_EQ(manager, std::unexpected(MakeAssetError(AssetError::kDependencyCycle)));
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Products/main"], 0U);
}

TEST_F(AssetRequest, RecursivePriorityAndDemotion)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            auto& products = view.Index.Products;
            auto edge = products.at(kMainKey).Product.Dependencies.front();
            auto& child = products.at(edge.Id).Product;
            edge.Id.SubId = 3;
            child.Dependencies.push_back(edge);
        }));
    const auto& table = detail::RecordTable::Of(*Manager);
    auto low = Ref(Three).LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kLow});
    ASSERT_TRUE(low && Manager->Pump(1));
    EXPECT_EQ(table.Inspect(Three).EffectivePriority, task::Priority::kLow);
    auto middle = Ref(One).LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kHigh});
    auto high = Ref(Main).LoadAsync(*Manager, {.Client = Client, .Priority = task::Priority::kCritical});
    ASSERT_TRUE(middle && high && Manager->Pump(1));
    EXPECT_EQ(table.Inspect(One).EffectivePriority, task::Priority::kCritical);
    EXPECT_EQ(table.Inspect(Three).EffectivePriority, task::Priority::kCritical);
    ASSERT_TRUE(high->Cancel() && Manager->Pump(1));
    EXPECT_EQ(table.Inspect(Three).EffectivePriority, task::Priority::kHigh);
    ASSERT_TRUE(middle->Cancel() && Manager->Pump(1));
    EXPECT_EQ(table.Inspect(Three).EffectivePriority, task::Priority::kLow);
    ASSERT_TRUE(Wait(*low) && low->Get<Sample>());
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
}

TEST_F(AssetRequest, FullQueueDoesNotReread)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            auto& products = view.Index.Products;
            auto edge = products.at(kMainKey).Product.Dependencies.front();
            edge.Id.SubId = 3;
            products.at(kMainKey).Product.Dependencies.push_back(edge);
        }));
    auto request = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(request && Wait(*request));
    ASSERT_TRUE(request->Get<Sample>());
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/main"), 1U);
    EXPECT_EQ(Manager->Inspect().Dependencies, 2U);
}
TEST_F(AssetRequest, JoinDuringFinalize)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto first = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(first && Manager->Pump(1));
    const auto attempt = first->InspectItem(0)->Attempt;
    AssetLoadHandle joined;
    std::function<void()> handoff = [&]
    {
        auto next = Ref(Three).LoadAsync(*Manager, {.Client = Client});
        ASSERT_TRUE(next);
        joined = std::move(*next);
        first->Release();
    };
    Observer().ConfigureSharedFixture({
        .LoaderContext = &handoff,
        .LoaderEvent =
            [](void* context, Event event) noexcept
        {
            if (event == Event::kFinalizeAllocate)
            {
                std::thread(*static_cast<std::function<void()>*>(context)).join();
            }
        },
    });
    const auto transferred = Until([&] { return joined.IsActive(); });
    Observer().ConfigureSharedFixture({});
    ASSERT_TRUE(transferred && Wait(joined) && joined.Get<Sample>());
    EXPECT_EQ(joined.InspectItem(0)->Attempt, attempt);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), 1U);
    EXPECT_EQ(Observer().Count(Event::kFinalizeAllocate), 1U);
}

TEST_F(AssetRequest, WithdrawnRetryPreservesFailure)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    Observer().ConfigureSharedFixture({.FailDecode = true});
    auto failed = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(failed && Wait(*failed));
    const auto report = failed->InspectItem(0);
    ASSERT_TRUE(report && report->Failure);
    Observer().ConfigureSharedFixture({});
    auto cancelled = Manager->Retry(*report, {.Client = Client});
    ASSERT_TRUE(cancelled && cancelled->Cancel());
    auto ordinary = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(ordinary && Wait(*ordinary));
    EXPECT_EQ(ordinary->InspectItem(0)->Failure, report->Failure);
    EXPECT_EQ(ordinary->InspectItem(0)->Attempt, report->Attempt);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
    auto released = Manager->Retry(*report, {.Client = Client});
    ASSERT_TRUE(released);
    released->Release();
    ASSERT_TRUE(Manager->Pump(1));
    auto a = Manager->Retry(*report, {.Client = Client});
    auto b = Manager->Retry(*report, {.Client = Client});
    ASSERT_TRUE(a && b && a->Cancel());
    ASSERT_TRUE(Wait(*b) && b->Get<Sample>());
    EXPECT_GT(b->InspectItem(0)->Attempt, report->Attempt);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 2U);
    EXPECT_FALSE(Manager->Retry(*report, {.Client = Client}));
}
void AssetRequest::CheckFinalizeHandoffs(bool gap)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    auto first = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(first && Manager->Pump(1));
    const auto attempt = first->InspectItem(0)->Attempt;
    AssetLoadHandle last;
    std::function<void()> handoff = [&]
    {
        auto middle = Ref(Three).LoadAsync(*Manager, {.Client = Client});
        ASSERT_TRUE(middle);
        first->Release();
        if (gap)
        {
            middle->Release();
        }
        auto next = Ref(Three).LoadAsync(*Manager, {.Client = Client});
        ASSERT_TRUE(next);
        middle->Release();
        last = std::move(*next);
    };
    Observer().ConfigureSharedFixture({
        .LoaderContext = &handoff,
        .LoaderEvent =
            [](void* context, Event event) noexcept
        {
            if (event == Event::kFinalizeAllocate)
            {
                std::thread(*static_cast<std::function<void()>*>(context)).join();
            }
        },
    });
    const auto transferred = Until([&] { return last.IsActive(); });
    Observer().ConfigureSharedFixture({});
    ASSERT_TRUE(transferred && Wait(last) && last.Get<Sample>());
    const auto count = gap ? 2U : 1U;
    EXPECT_EQ(last.InspectItem(0)->Attempt == attempt, !gap);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), count);
    EXPECT_EQ(Observer().Count(Event::kDecodeAllocate), count);
    EXPECT_EQ(Observer().Count(Event::kFinalizeAllocate), count);
}

TEST_F(AssetRequest, ConsecutiveFinalizeHandoffs) { CheckFinalizeHandoffs(false); }

TEST_F(AssetRequest, FinalizeHandoffAfterGap) { CheckFinalizeHandoffs(true); }

TEST_F(AssetRequest, RetryEachFailedChildFromRoot)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            auto& product = view.Index.Products.at(kMainKey).Product;
            auto edge = product.Dependencies.front();
            edge.Id.SubId = 3;
            product.Dependencies.push_back(edge);
        }));
    Observer().ConfigureSharedFixture({.FailDecode = true});
    auto one = Ref(One).LoadAsync(*Manager, {.Client = Client});
    auto three = Ref(Three).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(one && three && Wait(*one) && Wait(*three));
    ASSERT_TRUE(one->InspectItem(0)->Failure && three->InspectItem(0)->Failure);
    Observer().ConfigureSharedFixture({});
    auto root = Ref(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(root && Wait(*root));
    const auto first = root->InspectItem(0);
    ASSERT_TRUE(first && first->Failure);
    EXPECT_EQ(first->Id, One);
    auto next = Manager->Retry(*first, {.Client = Client});
    ASSERT_TRUE(next && Wait(*next));
    const auto second = next->InspectItem(0);
    ASSERT_TRUE(second && second->Failure);
    EXPECT_EQ(second->Id, Three);
    EXPECT_EQ(second->Requested.Id, Main);
    ASSERT_EQ(second->Chain.size(), 1U);
    EXPECT_EQ(second->Chain.front().Parent, Main);
    ASSERT_FALSE(second->Chain.front().Fields.empty());
    EXPECT_EQ(second->Chain.front().Fields.front().Id, Three);
    EXPECT_EQ(second->Attempt, three->InspectItem(0)->Attempt);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 2U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 1U);
    EXPECT_FALSE(Manager->Retry(*first, {.Client = Client}));
    auto recovered = Manager->Retry(*second, {.Client = Client});
    ASSERT_TRUE(recovered && Wait(*recovered) && recovered->Get<Sample>());
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/three"), 2U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/one"), 2U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/main"), 1U);
    EXPECT_EQ(Manager->Inspect().Dependencies, 2U);
}
} // namespace
} // namespace test
} // namespace pg::asset
