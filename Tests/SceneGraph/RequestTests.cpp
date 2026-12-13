#include "../ECS/EcsHostFixture.h"

#include <EcsError.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <World.h>
#include <WorldAccess.h>
#include <cstddef>
#include <expected>
#include <flecs.h>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace pg::scene
{
namespace
{
struct RootMarker
{
};

[[nodiscard]] LoadScene EmptyScene()
{
    return {.Recipe = {.Placement = {}, .Asset = {.Low = 1}, .Anchor = {}, .Nodes = {}}};
}

// NOLINTBEGIN(bugprone-unchecked-optional-access) ASSERT_TRUE 中止测试，之后才读取已验证的结果。
TEST(Requests, UnloadThenModifyUsesCommittedResidency)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();

    const ObjectKey key{.Placements = {}, .Node = {.Low = 1}};
    auto load = EmptyScene();
    load.Recipe.Nodes.push_back({
        .Key = key,
        .SourceAsset = load.Recipe.Asset,
        .Name = {},
        .Parent = {},
        .Components = {{.Id = kSceneSpatialComponent, .Fields = {}}},
    });
    const auto loaded = graph.Submit(std::move(load));
    ASSERT_TRUE(loaded);
    ASSERT_TRUE(graph.Flush());
    const auto created = loaded->Poll();
    ASSERT_TRUE(created);
    ASSERT_TRUE(created->Instance);
    const auto instance = *created->Instance;
    const auto node = graph.Find(instance, key);
    ASSERT_TRUE(node);

    const auto retained = graph.Submit(Retain{.Instance = instance, .Owner = "sequence"});
    const auto blocked = graph.Submit(Unload{instance});
    const auto modified = graph.Submit(Detach{.Node = *node});
    ASSERT_TRUE(retained);
    ASSERT_TRUE(blocked);
    ASSERT_TRUE(modified);
    ASSERT_TRUE(graph.Flush());
    const auto retainResult = retained->Poll();
    const auto blockResult = blocked->Poll();
    const auto modifyResult = modified->Poll();
    ASSERT_TRUE(retainResult);
    ASSERT_TRUE(retainResult->Residency);
    ASSERT_TRUE(blockResult);
    ASSERT_TRUE(modifyResult);
    EXPECT_EQ(blockResult->Request, blocked->Id());
    EXPECT_EQ(modifyResult->Request, modified->Id());
    EXPECT_EQ(blockResult->Kind, OutcomeKind::kFailed);
    EXPECT_EQ(modifyResult->Kind, OutcomeKind::kSucceeded);

    const auto released = graph.Submit(Release{*retainResult->Residency});
    const auto unloaded = graph.Submit(Unload{instance});
    const auto staleEdit = graph.Submit(Detach{.Node = *node});
    ASSERT_TRUE(released);
    ASSERT_TRUE(unloaded);
    ASSERT_TRUE(staleEdit);
    ASSERT_TRUE(graph.Flush());
    ASSERT_TRUE(released->Poll());
    const auto unloadResult = unloaded->Poll();
    const auto staleResult = staleEdit->Poll();
    ASSERT_TRUE(unloadResult);
    ASSERT_TRUE(staleResult);
    EXPECT_EQ(unloadResult->Request, unloaded->Id());
    EXPECT_EQ(staleResult->Request, staleEdit->Id());
    EXPECT_EQ(unloadResult->Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(staleResult->Kind, OutcomeKind::kFailed);
    EXPECT_EQ(staleResult->Report.Failure, ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    ASSERT_TRUE(graph.Flush());
    const auto unloadReadAgain = unloaded->Poll();
    const auto staleReadAgain = staleEdit->Poll();
    ASSERT_TRUE(unloadReadAgain);
    ASSERT_TRUE(staleReadAgain);
    EXPECT_EQ(unloadReadAgain->Request, unloaded->Id());
    EXPECT_EQ(staleReadAgain->Request, staleEdit->Id());
}

TEST(Requests, FifoAndNextSafePoint)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);

    auto& graph = (*borrow)->Scenes();
    const auto& native = (*borrow)->Native();
    native.component<RootMarker>();
    const auto joined = graph.Submit(EmptyScene());
    const auto missing = graph.Submit(Unload{});
    ASSERT_TRUE(joined);
    ASSERT_TRUE(missing);
    EXPECT_FALSE(joined->Poll());
    EXPECT_FALSE(missing->Poll());

    std::optional<RequestReceipt> fromListener;
    std::vector<SceneChangeKind> seenByFirst;
    std::vector<SceneChangeKind> seenBySecond;
    const auto first = graph.Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept
        {
            seenByFirst.push_back(change.Kind);
            if (change.Kind == SceneChangeKind::kAdded)
            {
                ASSERT_TRUE(joined->Poll());
                EXPECT_EQ(change.Request, joined->Id());
                EXPECT_FALSE(missing->Poll());
                ASSERT_EQ(change.Entities.size(), 1U);
                const auto root = native.entity(change.Entities.front().Entity);
                ASSERT_TRUE(root.is_alive());
                EXPECT_EQ(root.target(EcsChildOf).id(), 0U);
                root.add<RootMarker>();
                const auto queued = graph.Submit(Unload{change.Instance});
                ASSERT_TRUE(queued);
                fromListener = *queued;
                EXPECT_FALSE(graph.Flush());
            }
        },
    });
    const auto second = graph.Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept
        {
            seenBySecond.push_back(change.Kind);
            const auto query = native.query<const RootMarker>();
            ASSERT_EQ(change.Entities.size(), 1U);
            if (change.Kind == SceneChangeKind::kAdded)
            {
                EXPECT_EQ(query.count(), 1);
                EXPECT_EQ(query.first().id(), change.Entities.front().Entity);
                ASSERT_TRUE(fromListener);
                EXPECT_FALSE(fromListener->Poll());
            }
            else
            {
                EXPECT_EQ(query.count(), 0);
                EXPECT_FALSE(native.entity(change.Entities.front().Entity).is_alive());
            }
        },
    });
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);

    const auto unrelatedParent = native.entity();
    const auto previousScope = native.set_scope(unrelatedParent);
    ASSERT_TRUE(graph.Flush());
    native.set_scope(previousScope);
    const auto joinedResult = joined->Poll();
    const auto missingResult = missing->Poll();
    ASSERT_TRUE(joinedResult);
    ASSERT_TRUE(missingResult);
    EXPECT_EQ(joinedResult->Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(joinedResult->Request, joined->Id());
    EXPECT_EQ(missingResult->Kind, OutcomeKind::kFailed);
    EXPECT_EQ(missingResult->Request, missing->Id());
    EXPECT_EQ(missingResult->Report.World, *world);
    EXPECT_TRUE(missingResult->Report.Failure);
    ASSERT_TRUE(fromListener);
    EXPECT_FALSE(fromListener->Poll());
    EXPECT_EQ(seenByFirst, std::vector{SceneChangeKind::kAdded});
    EXPECT_EQ(seenBySecond, seenByFirst);

    ASSERT_TRUE(graph.Flush());
    const auto retired = fromListener->Poll();
    ASSERT_TRUE(retired);
    EXPECT_EQ(retired->Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(retired->Request, fromListener->Id());
    const std::vector expectedStructure{SceneChangeKind::kAdded, SceneChangeKind::kRetired};
    EXPECT_EQ(seenByFirst, expectedStructure);
    EXPECT_EQ(seenBySecond, expectedStructure);
    ASSERT_TRUE(graph.Flush());
    EXPECT_EQ(seenBySecond, expectedStructure);
}

TEST(Requests, SubscriptionsCanChangeDuringDispatch)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();

    std::optional<Subscription> self;
    std::optional<Subscription> canceled;
    std::optional<Subscription> added;
    int canceledCalls{};
    int addedCalls{};
    auto lifetime = std::make_shared<int>(0);
    const std::weak_ptr lifetimeCheck{lifetime};
    auto first = graph.Subscribe(SceneListener{
        [&, held = std::move(lifetime)](const SceneChange&) noexcept
        {
            self.reset();
            canceled.reset();
            EXPECT_FALSE(lifetimeCheck.expired());
            ++*held;
            auto registration = graph.Subscribe(SceneListener{
                [&](const SceneChange&) noexcept { ++addedCalls; },
            });
            ASSERT_TRUE(registration);
            added.emplace(std::move(*registration));
        },
    });
    ASSERT_TRUE(first);
    self.emplace(std::move(*first));
    auto second = graph.Subscribe(SceneListener{
        [&](const SceneChange&) noexcept { ++canceledCalls; },
    });
    ASSERT_TRUE(second);
    canceled.emplace(std::move(*second));

    ASSERT_TRUE(graph.Submit(EmptyScene()));
    ASSERT_TRUE(graph.Flush());
    EXPECT_EQ(canceledCalls, 0);
    EXPECT_EQ(addedCalls, 0);
    EXPECT_TRUE(lifetimeCheck.expired());
    ASSERT_TRUE(graph.Submit(EmptyScene()));
    ASSERT_TRUE(graph.Flush());
    EXPECT_EQ(addedCalls, 1);
}

TEST(Requests, RetirePending)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();

    auto lifetime = std::make_shared<int>(0);
    const std::weak_ptr lifetimeCheck{lifetime};
    const auto listener = graph.Subscribe(SceneListener{
        [held = std::move(lifetime)](const SceneChange&) noexcept { ++*held; },
    });
    ASSERT_TRUE(listener);
    const auto pending = graph.Submit(EmptyScene());
    const auto missing = graph.Submit(Unload{});
    ASSERT_TRUE(pending);
    ASSERT_TRUE(missing);
    EXPECT_FALSE(pending->Poll());
    EXPECT_FALSE(lifetimeCheck.expired());

    borrow->Release();
    ASSERT_TRUE(host.BeginCloseScope(*world, report));
    ASSERT_TRUE(host.TryFinishCloseScope(*world, report));
    EXPECT_TRUE(lifetimeCheck.expired());
    ASSERT_TRUE(host.BeginShutdown(report));
    ASSERT_TRUE(host.TryFinishShutdown(report));

    for (const auto* receipt : {&*pending, &*missing})
    {
        const auto outcome = receipt->Poll();
        ASSERT_TRUE(outcome);
        EXPECT_EQ(outcome->Kind, OutcomeKind::kCanceled);
        EXPECT_EQ(outcome->Request, receipt->Id());
        EXPECT_EQ(outcome->Report.World, *world);
        const auto repeated = receipt->Poll();
        ASSERT_TRUE(repeated);
        EXPECT_EQ(repeated->Kind, OutcomeKind::kCanceled);
    }
}

TEST(Requests, BeginCloseStopsAdmissionBeforeFinishing)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto completed = graph.Submit(EmptyScene());
    ASSERT_TRUE(completed);
    ASSERT_TRUE(graph.Flush());
    int notifications{};
    const auto listener = graph.Subscribe(SceneListener{
        [&](const SceneChange&) noexcept { ++notifications; },
    });
    ASSERT_TRUE(listener);
    const auto pending = graph.Submit(EmptyScene());
    ASSERT_TRUE(pending);

    ASSERT_TRUE(host.BeginCloseScope(*world, report));
    const auto canceledBeforeFinish = pending->Poll();
    const auto completedBeforeFinish = completed->Poll();
    EXPECT_TRUE(canceledBeforeFinish);
    ASSERT_TRUE(completedBeforeFinish);
    EXPECT_EQ(completedBeforeFinish->Kind, OutcomeKind::kSucceeded);
    EXPECT_FALSE(access->TryBorrow());
    const auto stopping = std::unexpected(ecs::MakeEcsError(ecs::EcsError::kWorldStopping));
    EXPECT_EQ(graph.Submit(EmptyScene()), stopping);
    EXPECT_EQ(graph.Subscribe(SceneListener{[](const SceneChange&) noexcept {}}), stopping);
    EXPECT_EQ(graph.Flush(), stopping);
    EXPECT_EQ((*borrow)->Progress(0.25), stopping);
    EXPECT_EQ(notifications, 0);

    borrow->Release();
    ASSERT_TRUE(host.TryFinishCloseScope(*world, report));
    const auto firstRead = pending->Poll();
    const auto secondRead = pending->Poll();
    ASSERT_TRUE(firstRead);
    ASSERT_TRUE(secondRead);
    EXPECT_EQ(firstRead->Kind, OutcomeKind::kCanceled);
    EXPECT_EQ(secondRead->Kind, firstRead->Kind);
    EXPECT_EQ(secondRead->Request, pending->Id());
    EXPECT_EQ(secondRead->Report.Failure, stopping.error());
    ASSERT_TRUE(canceledBeforeFinish);
    EXPECT_EQ(canceledBeforeFinish->Kind, secondRead->Kind);
    EXPECT_EQ(canceledBeforeFinish->Request, secondRead->Request);
    EXPECT_EQ(canceledBeforeFinish->Report.Failure, secondRead->Report.Failure);
    const auto alreadyCompleted = completed->Poll();
    ASSERT_TRUE(alreadyCompleted);
    EXPECT_EQ(alreadyCompleted->Kind, completedBeforeFinish->Kind);
    EXPECT_EQ(alreadyCompleted->Instance, completedBeforeFinish->Instance);
    EXPECT_EQ(notifications, 0);
}

TEST(Requests, ProgressFlushesAfterSystemEvenWhenQuitting)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto& native = (*borrow)->Native();
    native.component<RootMarker>();
    native.entity().add<RootMarker>();

    std::optional<RequestReceipt> fromSystem;
    native.system<const RootMarker>().each(
        [&](const RootMarker&) noexcept
        {
            const auto queued = graph.Submit(EmptyScene());
            ASSERT_TRUE(queued);
            fromSystem = *queued;
            EXPECT_FALSE(graph.Flush());
            EXPECT_FALSE((*borrow)->Progress(0.25));
            EXPECT_FALSE(fromSystem->Poll());
            native.quit();
        });
    const auto progressed = (*borrow)->Progress(0.25);
    ASSERT_TRUE(progressed);
    EXPECT_FALSE(*progressed);
    ASSERT_TRUE(fromSystem);
    const auto outcome = fromSystem->Poll();
    ASSERT_TRUE(outcome);
    EXPECT_EQ(outcome->Kind, OutcomeKind::kSucceeded);
}

TEST(Requests, ReadonlyWorldDefersExplicitFlush)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto& native = (*borrow)->Native();
    const auto queued = graph.Submit(EmptyScene());
    ASSERT_TRUE(queued);

    native.readonly_begin();
    EXPECT_FALSE(graph.Flush());
    EXPECT_FALSE((*borrow)->Progress(0.25));
    EXPECT_FALSE(queued->Poll());
    native.readonly_end();
    ASSERT_TRUE(graph.Flush());
    const auto outcome = queued->Poll();
    ASSERT_TRUE(outcome);
    EXPECT_EQ(outcome->Kind, OutcomeKind::kSucceeded);
}

TEST(Requests, ReusedSlotRejectsRetiredGeneration)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();

    const PlacementId originalPlacement{.Low = 3};
    auto command = EmptyScene();
    command.Recipe.Placement = {originalPlacement};
    const auto original = graph.Submit(command);
    ASSERT_TRUE(original);
    command.Recipe.Placement.clear();
    ASSERT_TRUE(graph.Flush());
    const auto accepted = original->Poll();
    ASSERT_TRUE(accepted);
    ASSERT_TRUE(accepted->Instance);
    EXPECT_EQ(accepted->Report.Placements, std::vector{originalPlacement});
    const auto originalId = *accepted->Instance;

    const auto retired = graph.Submit(Unload{.Instance = originalId});
    const auto replacement = graph.Submit(EmptyScene());
    const auto stale = graph.Submit(Unload{.Instance = originalId});
    ASSERT_TRUE(retired);
    ASSERT_TRUE(replacement);
    ASSERT_TRUE(stale);
    ASSERT_TRUE(graph.Flush());
    const auto retiredOutcome = retired->Poll();
    const auto replacementOutcome = replacement->Poll();
    const auto staleOutcome = stale->Poll();
    ASSERT_TRUE(retiredOutcome);
    ASSERT_TRUE(replacementOutcome);
    ASSERT_TRUE(staleOutcome);
    EXPECT_EQ(retiredOutcome->Kind, OutcomeKind::kSucceeded);
    ASSERT_TRUE(replacementOutcome->Instance);
    EXPECT_EQ(replacementOutcome->Instance->World, *world);
    EXPECT_EQ(replacementOutcome->Instance->Slot, originalId.Slot);
    EXPECT_NE(replacementOutcome->Instance->Generation, originalId.Generation);
    EXPECT_EQ(staleOutcome->Kind, OutcomeKind::kFailed);
    EXPECT_EQ(staleOutcome->Report.Instance, originalId);

    const auto removeReplacement = graph.Submit(Unload{.Instance = *replacementOutcome->Instance});
    ASSERT_TRUE(removeReplacement);
    ASSERT_TRUE(graph.Flush());
    const auto removed = removeReplacement->Poll();
    ASSERT_TRUE(removed);
    EXPECT_EQ(removed->Kind, OutcomeKind::kSucceeded);
}

#if PG_ENABLE_ASSERTS && GTEST_HAS_DEATH_TEST
TEST(RequestsDeathTest, ManagedChildOfRejectsNativeWrite)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto& native = (*borrow)->Native();
    std::optional<EntityRef> entity;
    const auto listener = graph.Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept { entity = change.Entities.front(); },
    });
    ASSERT_TRUE(listener);
    ASSERT_TRUE(graph.Submit(EmptyScene()));
    ASSERT_TRUE(graph.Flush());
    ASSERT_TRUE(entity);
    const auto root = native.entity(entity->Entity);
    ASSERT_TRUE(root.is_alive());
    const auto outsideParent = native.entity();
    const auto outsideChild = native.entity().child_of(outsideParent);
    EXPECT_EQ(outsideChild.target(EcsChildOf).id(), outsideParent.id());
    EXPECT_DEATH(root.child_of(outsideParent), "");
}
#endif

#if PG_ENABLE_ASSERTS
TEST(Requests, ChildOfObserverMatchesDisabledAndPrefab)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto world = host.CreateWorld(*context, report);
    ASSERT_TRUE(world);
    const auto access = ecs::AcquireWorld(host, *world);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    const auto& native = (*borrow)->Native();
    const auto parent = native.entity();
    const auto ordinary = native.entity().child_of(parent);
    const auto disabled = native.entity().child_of(parent).disable();
#ifdef FLECS_PREFAB
    const auto prefab = native.entity().child_of(parent).add(EcsPrefab);
#endif

    // 通过 flecs 公共查询接口检查观察器的匹配范围。
    // NOLINTBEGIN(misc-include-cleaner) flecs.h 提供未标注重导出的 ecs_pair 和 ecs_id。
    auto observers = ecs_each_id(native.c_ptr(), ecs_pair(ecs_id(EcsPoly), EcsObserver));
    const auto childOf = ecs_pair(EcsChildOf, EcsWildcard);
    // NOLINTEND(misc-include-cleaner)
    const auto matches = [](const ecs_query_t* query, ecs_entity_t entity)
    {
        ecs_iter_t result{};
        if (!ecs_query_has(query, entity, &result))
        {
            return false;
        }
        ecs_iter_fini(&result);
        return true;
    };
    int matched{};
    while (ecs_each_next(&observers))
    {
        for (const auto id : std::span{observers.entities, static_cast<std::size_t>(observers.count)})
        {
            const auto* observer = ecs_observer_get(native.c_ptr(), id);
            if (observer == nullptr || observer->query == nullptr || observer->query->term_count != 1 ||
                observer->query->terms->id != childOf)
            {
                continue;
            }
            ++matched;
            EXPECT_TRUE(matches(observer->query, ordinary.id()));
            EXPECT_TRUE(matches(observer->query, disabled.id()));
            constexpr auto kMatchAll = EcsQueryMatchDisabled | EcsQueryMatchPrefab;
            EXPECT_EQ(observer->query->flags & kMatchAll, kMatchAll);
#ifdef FLECS_PREFAB
            EXPECT_TRUE(matches(observer->query, prefab.id()));
#endif
        }
    }
    EXPECT_EQ(matched, 1);
}
#endif
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::scene
