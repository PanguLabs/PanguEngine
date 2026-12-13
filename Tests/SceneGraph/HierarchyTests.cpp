#include "../ECS/EcsHostFixture.h"

#include <EcsError.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <cstddef>
#include <cstdint>
#include <flecs.h>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pg::scene
{
namespace
{
constexpr AssetId kAsset{.Low = 1};
constexpr ObjectKey kParent{.Placements = {}, .Node = {.Low = 1}};
constexpr ObjectKey kChild{.Placements = {}, .Node = {.Low = 2}};
constexpr ObjectKey kLeaf{.Placements = {}, .Node = {.Low = 3}};
constexpr ObjectKey kOther{.Placements = {}, .Node = {.Low = 4}};
constexpr double kTolerance = 1e-8;

[[nodiscard]] NodeRecipe Node(ObjectKey key, std::optional<ObjectKey> parent = {}, bool spatial = true)
{
    NodeRecipe node{
        .Key = std::move(key),
        .SourceAsset = kAsset,
        .Name = {},
        .Parent = std::move(parent),
        .Components = {},
    };
    if (spatial)
    {
        node.Components.push_back({.Id = kSceneSpatialComponent, .Fields = {}});
    }
    return node;
}

[[nodiscard]] AffineTransform Pose(double x, double sx = 1, double sy = 1)
{
    AffineTransform result;
    result.Elements.at(0) = sx;
    result.Elements.at(5) = sy;
    result.Elements.at(12) = x;
    return result;
}

void ExpectPose(const AffineTransform& actual, const AffineTransform& expected)
{
    for (std::size_t index = 0; index < actual.Elements.size(); ++index)
    {
        EXPECT_NEAR(actual.Elements.at(index), expected.Elements.at(index), kTolerance) << index;
    }
}

class Hierarchy : public testing::Test
{
protected:
    void SetUp() override
    {
        engine::HostOperationReport report;
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, report));
        const auto context = Host.CreateContext(report);
        ASSERT_TRUE(context);
        const auto world = Host.CreateWorld(*context, report);
        ASSERT_TRUE(world);
        Scope = *world;
        const auto access = ecs::AcquireWorld(Host, Scope);
        ASSERT_TRUE(access);
        auto borrow = access->TryBorrow();
        ASSERT_TRUE(borrow);
        Borrow.emplace(std::move(*borrow));
        Native().component<SceneSpatial>();
    }

    // SetUp 成功后才进入测试，CloseWorld 后不再访问 World。
    // NOLINTBEGIN(bugprone-unchecked-optional-access)
    [[nodiscard]] SceneGraph& Graph() { return (*Borrow)->Scenes(); }
    [[nodiscard]] flecs::world& Native() { return (*Borrow)->Native(); }
    // NOLINTEND(bugprone-unchecked-optional-access)

    [[nodiscard]] CommandOutcome Run(SceneCommand command)
    {
        const auto receipt = Graph().Submit(std::move(command));
        if (!receipt)
        {
            ADD_FAILURE() << "Submit failed";
            return {};
        }
        EXPECT_FALSE(receipt->Poll());
        EXPECT_TRUE(Graph().Flush());
        const auto outcome = receipt->Poll();
        if (!outcome)
        {
            ADD_FAILURE() << "Missing request result";
            return {};
        }
        EXPECT_EQ(outcome->Request, receipt->Id());
        return *outcome;
    }

    [[nodiscard]] SceneInstanceId Load(std::vector<NodeRecipe> nodes)
    {
        const auto result = Run(LoadScene{
            .Recipe =
                {
                    .Placement = {{.Low = ++LastPlacement}},
                    .Asset = kAsset,
                    .Anchor = {},
                    .Nodes = std::move(nodes),
                },
        });
        EXPECT_EQ(result.Kind, OutcomeKind::kSucceeded);
        EXPECT_TRUE(result.Instance);
        return result.Instance.value_or(SceneInstanceId{});
    }

    [[nodiscard]] EntityRef Find(SceneInstanceId instance, const ObjectKey& key)
    {
        const auto ref = Graph().Find(instance, key);
        EXPECT_TRUE(ref);
        return ref.value_or(EntityRef{});
    }

    [[nodiscard]] AffineTransform WorldPose(EntityRef entity)
    {
        const auto pose = Graph().WorldTransform(entity);
        EXPECT_TRUE(pose);
        return pose.value_or(AffineTransform{});
    }

    [[nodiscard]] SceneSpatial Spatial(EntityRef entity)
    {
        const auto* value = Native().entity(entity.Entity).try_get<SceneSpatial>();
        EXPECT_NE(value, nullptr);
        return value == nullptr ? SceneSpatial{} : *value;
    }

    void CloseWorld()
    {
        Borrow.reset();
        engine::HostOperationReport report;
        EXPECT_TRUE(Host.BeginCloseScope(Scope, report));
        EXPECT_TRUE(Host.TryFinishCloseScope(Scope, report));
    }

private:
    engine::EngineHost Host;
    module::ScopeHandle Scope;
    std::optional<module::ScopeBorrow<ecs::World>> Borrow;
    std::uint64_t LastPlacement{};
};
} // namespace

// NOLINTBEGIN(bugprone-unchecked-optional-access) ASSERT_TRUE 失败会中止测试。
TEST_F(Hierarchy, TransferAndUnload)
{
    const auto source = Load({Node(kParent), Node(kChild, kParent, false), Node(kLeaf, kChild)});
    const auto destination = Load({Node(kParent), Node(kChild, kParent, false), Node(kLeaf, kChild)});
    const auto moved = Find(source, kChild);
    const auto leaf = Find(source, kLeaf);
    const auto destinationLeaf = Find(destination, kLeaf);
    const auto newParent = Find(destination, kParent);
    ASSERT_TRUE(Graph().SetLocalTransform(Find(source, kParent), Pose(7, 2, 3)));
    ASSERT_TRUE(Graph().SetLocalTransform(newParent, Pose(-5, 4, 6)));
    const auto before = WorldPose(leaf);
    const auto originalEntity = Graph().Resolve(moved);
    ASSERT_TRUE(originalEntity);
    EXPECT_EQ(Run(Reparent{moved, newParent}).Kind, OutcomeKind::kFailed);
    EXPECT_EQ(Run(Transfer{moved, newParent}).Kind, OutcomeKind::kSucceeded);
    const auto resolvedAfterTransfer = Graph().Resolve(moved);
    ASSERT_TRUE(resolvedAfterTransfer);
    EXPECT_EQ(resolvedAfterTransfer->id(), originalEntity->id());
    EXPECT_EQ(resolvedAfterTransfer->parent().id(), newParent.Entity);
    EXPECT_FALSE(Graph().Find(source, kChild));
    EXPECT_FALSE(Graph().Find(source, kLeaf));
    EXPECT_EQ(Find(destination, kLeaf), destinationLeaf);
    ExpectPose(WorldPose(leaf), before);
    EXPECT_EQ(Run(Unload{source}).Kind, OutcomeKind::kSucceeded);
    EXPECT_TRUE(Graph().Resolve(leaf));
    EXPECT_EQ(Run(Unload{destination}).Kind, OutcomeKind::kSucceeded);
    EXPECT_FALSE(Graph().Resolve(leaf));
}

TEST_F(Hierarchy, FollowerContinuity)
{
    const auto owner = Load({Node(kParent), Node(kChild, kParent, false), Node(kLeaf, kChild)});
    const auto other = Load({Node(kOther)});
    const auto parent = Find(owner, kParent);
    const auto leaf = Find(owner, kLeaf);
    const auto origin = Find(other, kOther);
    AffineTransform rotation;
    rotation.Elements.at(0) = 0;
    rotation.Elements.at(1) = 2;
    rotation.Elements.at(4) = -3;
    rotation.Elements.at(5) = 0;
    EXPECT_TRUE(Graph().SetLocalTransform(origin, rotation));
    EXPECT_TRUE(Graph().SetLocalTransform(parent, Pose(0, 0)));
    EXPECT_EQ(Run(Attach{leaf, origin, Pose(3)}).Kind, OutcomeKind::kSucceeded);
    const auto attached = WorldPose(leaf);
    rotation.Elements.at(13) = 6;
    ExpectPose(attached, rotation);

    EXPECT_EQ(Run(Detach{leaf}).Kind, OutcomeKind::kFailed);
    EXPECT_EQ(Spatial(leaf).Origin, origin);
    EXPECT_EQ(Spatial(leaf).Local, Pose(3));
    ExpectPose(WorldPose(leaf), attached);
    const auto retired = Run(Unload{other});
    ASSERT_EQ(retired.Kind, OutcomeKind::kSucceeded);
    ASSERT_EQ(retired.Report.FollowerFallbacks.size(), 1U);
    EXPECT_EQ(retired.Report.FollowerFallbacks.front().Node, leaf);
    EXPECT_EQ(retired.Report.FollowerFallbacks.front().Target, origin);
    EXPECT_EQ(retired.Report.FollowerFallbacks.front().Reason, TransformFallbackReason::kUnrepresentable);
    EXPECT_EQ(Native().entity(leaf.Entity).parent().id(), Find(owner, kChild).Entity);
    ExpectPose(WorldPose(leaf), attached);

    auto walked = attached;
    walked.Elements.at(12) += 10;
    ASSERT_TRUE(Graph().SetLocalTransform(leaf, walked));
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(2, 2, 4)));
    ASSERT_TRUE(Graph().Flush());
    ExpectPose(WorldPose(leaf), walked);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(5, 2, 4)));
    walked.Elements.at(12) += 3;
    ExpectPose(WorldPose(leaf), walked);
}

TEST_F(Hierarchy, Residency)
{
    const auto instance = Load({Node(kParent)});
    const auto node = Find(instance, kParent);
    const auto first = Run(Retain{.Instance = instance, .Owner = "escort"});
    const auto second = Run(Retain{.Instance = instance, .Owner = "streaming"});
    ASSERT_TRUE(first.Residency);
    ASSERT_TRUE(second.Residency);
    EXPECT_NE(first.Residency, second.Residency);
    EXPECT_EQ(Run(Release{*first.Residency}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Run(Release{*first.Residency}).Kind, OutcomeKind::kFailed);
    const auto blocked = Run(Unload{instance});
    EXPECT_EQ(blocked.Kind, OutcomeKind::kFailed);
    EXPECT_EQ(blocked.Report.Failure, ecs::MakeEcsError(ecs::EcsError::kSceneRetained));
    ASSERT_EQ(blocked.Report.Holders.size(), 1U);
    EXPECT_EQ(blocked.Report.Holders.front().Owner, "streaming");
    EXPECT_EQ(blocked.Report.Holders.front().Id, *second.Residency);
    EXPECT_TRUE(Graph().Resolve(node));
    EXPECT_EQ(Run(Release{*second.Residency}).Kind, OutcomeKind::kSucceeded);
    EXPECT_TRUE(Graph().Resolve(node));
    EXPECT_EQ(Run(Unload{instance}).Kind, OutcomeKind::kSucceeded);
    const auto reloaded = Load({Node(kParent)});
    EXPECT_NE(reloaded, instance);
    EXPECT_EQ(Run(Release{*second.Residency}).Kind, OutcomeKind::kFailed);
    const auto heldAtRetirement = Run(Retain{.Instance = reloaded, .Owner = "shutdown"});
    ASSERT_TRUE(heldAtRetirement.Residency);
    const auto queued = Graph().Submit(Release{*heldAtRetirement.Residency});
    ASSERT_TRUE(queued);
    CloseWorld();
    const auto canceled = queued->Poll();
    ASSERT_TRUE(canceled);
    EXPECT_EQ(canceled->Kind, OutcomeKind::kCanceled);
    EXPECT_EQ(canceled->Request, queued->Id());
}

TEST_F(Hierarchy, SingularReferenceCanRepresentCurrentPose)
{
    const auto instance = Load({Node(kParent), Node(kChild, kParent), Node(kOther)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    const auto target = Find(instance, kOther);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(4, 0, 2)));
    ASSERT_TRUE(Graph().SetLocalTransform(target, Pose(4, 0, 4)));
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(3, 7, 5)));
    const auto before = WorldPose(child);
    EXPECT_EQ(Run(Attach{child, target}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Spatial(child).Origin, target);
    ExpectPose(WorldPose(child), before);
    EXPECT_EQ(Run(Detach{child}).Kind, OutcomeKind::kSucceeded);
    EXPECT_FALSE(Spatial(child).Origin);
    ExpectPose(WorldPose(child), before);
}

TEST_F(Hierarchy, DestroySnapshotsRelatedFollowersAndRetriesCyclicInheritance)
{
    const auto owner = Load({Node(kParent), Node(kChild, kParent), Node(kLeaf, kChild)});
    const auto targetScene = Load({Node(kOther)});
    const auto parent = Find(owner, kParent);
    const auto follower = Find(owner, kChild);
    const auto second = Find(owner, kLeaf);
    const auto target = Find(targetScene, kOther);
    ASSERT_TRUE(Graph().SetLocalTransform(target, Pose(8, 3, 5)));
    ASSERT_EQ(Run(Attach{follower, target, Pose(2)}).Kind, OutcomeKind::kSucceeded);
    ASSERT_EQ(Run(Attach{second, target, Pose(5)}).Kind, OutcomeKind::kSucceeded);
    ASSERT_EQ(Run(Attach{parent, follower, Pose(3)}).Kind, OutcomeKind::kSucceeded);
    const auto followerBefore = WorldPose(follower);
    const auto secondBefore = WorldPose(second);

    const auto retired = Run(Destroy{target});
    ASSERT_EQ(retired.Kind, OutcomeKind::kSucceeded);
    ASSERT_EQ(retired.Report.FollowerFallbacks.size(), 1U);
    EXPECT_EQ(retired.Report.FollowerFallbacks.front().Node, follower);
    EXPECT_EQ(retired.Report.FollowerFallbacks.front().Reason, TransformFallbackReason::kCycle);
    EXPECT_FALSE(Graph().Resolve(target));
    EXPECT_FALSE(Graph().Find(targetScene, kOther));
    EXPECT_FALSE(Spatial(follower).Origin);
    EXPECT_FALSE(Spatial(second).Origin);
    ExpectPose(WorldPose(follower), followerBefore);
    ExpectPose(WorldPose(second), secondBefore);

    auto walked = followerBefore;
    walked.Elements.at(12) += 10;
    ASSERT_TRUE(Graph().SetLocalTransform(follower, walked));
    ASSERT_EQ(Run(Detach{parent}).Kind, OutcomeKind::kSucceeded);
    ExpectPose(WorldPose(follower), walked);
    ASSERT_TRUE(Graph().Flush());
    ExpectPose(WorldPose(follower), walked);
    auto parentMoved = WorldPose(parent);
    parentMoved.Elements.at(12) += 5;
    ASSERT_TRUE(Graph().SetLocalTransform(parent, parentMoved));
    walked.Elements.at(12) += 5;
    ExpectPose(WorldPose(follower), walked);
    EXPECT_EQ(Run(Unload{targetScene}).Kind, OutcomeKind::kSucceeded);
}

TEST_F(Hierarchy, MixedCycleAndCrossWorldAttachPreservePublishedState)
{
    const auto instance = Load({Node(kParent), Node(kChild, {}, false), Node(kLeaf, kChild), Node(kOther)});
    const auto parent = Find(instance, kParent);
    const auto bridge = Find(instance, kChild);
    const auto leaf = Find(instance, kLeaf);
    const auto other = Find(instance, kOther);
    ASSERT_TRUE(Graph().SetLocalTransform(leaf, Pose(6, 3, 5)));
    ASSERT_EQ(Run(Attach{parent, leaf, Pose(2)}).Kind, OutcomeKind::kSucceeded);
    const auto leafBefore = WorldPose(leaf);
    const auto originalParent = Native().entity(bridge.Entity).parent().id();
    EXPECT_EQ(Run(Reparent{bridge, parent}).Kind, OutcomeKind::kFailed);
    EXPECT_EQ(Native().entity(bridge.Entity).parent().id(), originalParent);
    EXPECT_EQ(Run(Attach{leaf, parent}).Kind, OutcomeKind::kFailed);
    EXPECT_EQ(Run(Attach{leaf, leaf}).Kind, OutcomeKind::kFailed);
    auto foreign = other;
    foreign.World = {};
    EXPECT_EQ(Run(Attach{leaf, foreign, Pose(9)}).Kind, OutcomeKind::kFailed);
    EXPECT_FALSE(Spatial(leaf).Origin);
    EXPECT_EQ(Spatial(leaf).Local, Pose(6, 3, 5));
    EXPECT_EQ(Spatial(parent).Origin, leaf);
    EXPECT_EQ(Spatial(parent).Local, Pose(2));
    ExpectPose(WorldPose(leaf), leafBefore);
}

TEST_F(Hierarchy, NativeQueryUsesCommittedTransforms)
{
    const auto instance = Load({Node(kParent), Node(kChild, kParent, false)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(8, 2, 3)));
    const auto nativeChild = Native().entity(child.Entity);
    const auto childWorld = Graph().WorldTransform(nativeChild);
    ASSERT_TRUE(childWorld);
    ExpectPose(*childWorld, Pose(8, 2, 3));
    EXPECT_FALSE(Graph().SetLocalTransform(child, Pose(9)));
    const flecs::world foreign;
    EXPECT_FALSE(Graph().WorldTransform(foreign.entity()));
    ASSERT_EQ(Run(Destroy{child}).Kind, OutcomeKind::kSucceeded);
    EXPECT_FALSE(Graph().WorldTransform(nativeChild));
}

TEST_F(Hierarchy, FailedUnloadLeavesFollowerAndOthersUnchanged)
{
    const auto owner = Load({Node(kParent), Node(kChild)});
    const auto other = Load({Node(kOther)});
    const auto first = Find(owner, kParent);
    const auto second = Find(owner, kChild);
    const auto origin = Find(other, kOther);
    ASSERT_EQ(Run(Attach{first, origin, Pose(2)}).Kind, OutcomeKind::kSucceeded);
    ASSERT_EQ(Run(Attach{second, origin, Pose(5)}).Kind, OutcomeKind::kSucceeded);
    // 原生 API 可更新 Local。无法求值的跟随者让整个删除准备失败。
    auto invalid = Spatial(second);
    invalid.Local.Elements.back() = 0;
    Native().entity(second.Entity).set(invalid);
    const auto failed = Run(Unload{other});
    EXPECT_EQ(failed.Kind, OutcomeKind::kFailed);
    EXPECT_EQ(failed.Report.Node, second);
    EXPECT_TRUE(failed.Report.FollowerFallbacks.empty());
    EXPECT_EQ(Spatial(first).Origin, origin);
    EXPECT_EQ(Spatial(second).Origin, origin);
    ExpectPose(WorldPose(first), Pose(2));
    EXPECT_TRUE(Graph().Resolve(origin));
}

TEST_F(Hierarchy, ReparentPreservesWorldAcrossNonspatialAncestors)
{
    const auto instance = Load({Node(kParent), Node(kChild, kParent), Node(kOther, {}, false)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    const auto bridge = Find(instance, kOther);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(9, 3, 4)));
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(6, 5, 2)));
    const auto before = WorldPose(child);
    const auto listener = Graph().Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept
        {
            EXPECT_EQ(change.Kind, SceneChangeKind::kModified);
            EXPECT_EQ(Native().entity(child.Entity).parent().id(), bridge.Entity);
            ExpectPose(WorldPose(child), before);
            EXPECT_FALSE(Graph().SetLocalTransform(child, Pose(0)));
        },
    });
    ASSERT_TRUE(listener);
    EXPECT_EQ(Run(Reparent{child, bridge}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Native().entity(child.Entity).parent().id(), bridge.Entity);
    ExpectPose(WorldPose(child), before);
}

TEST_F(Hierarchy, RankDeficientRotatedReferenceChecksRepresentability)
{
    const auto instance = Load({Node(kParent), Node(kChild, kParent), Node(kOther)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    const auto target = Find(instance, kOther);
    AffineTransform collapsed;
    collapsed.Elements.at(0) = 0;
    collapsed.Elements.at(1) = 2;
    collapsed.Elements.at(4) = 0;
    collapsed.Elements.at(5) = 4;
    ASSERT_TRUE(Graph().SetLocalTransform(parent, collapsed));
    collapsed.Elements.at(5) = 3;
    ASSERT_TRUE(Graph().SetLocalTransform(target, collapsed));
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(3, 7, 5)));
    const auto expected = WorldPose(child);
    EXPECT_EQ(Run(Attach{child, target}).Kind, OutcomeKind::kSucceeded);
    ExpectPose(WorldPose(child), expected);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(7)));
    EXPECT_EQ(Run(Detach{child}).Kind, OutcomeKind::kSucceeded);
    ExpectPose(WorldPose(child), expected);
    EXPECT_EQ(Run(Attach{parent, target}).Kind, OutcomeKind::kFailed);
    ExpectPose(WorldPose(parent), Pose(7));
}

TEST_F(Hierarchy, CollapsedTranslationCannotMoveEvenAtLargeWorldCoordinates)
{
    constexpr double kOrigin = 1e16;
    const auto instance = Load({Node(kParent), Node(kChild)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(kOrigin, 0)));
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(kOrigin + 10, 0)));
    const auto rejected = Run(Attach{.Node = child, .Origin = parent});
    EXPECT_EQ(rejected.Kind, OutcomeKind::kFailed);
    EXPECT_EQ(rejected.Report.Failure, ecs::MakeEcsError(ecs::EcsError::kScenePoseUnrepresentable));
    EXPECT_FALSE(Spatial(child).Origin);
    EXPECT_EQ(WorldPose(child), Pose(kOrigin + 10, 0));
}

TEST_F(Hierarchy, AttachRejectsWorldPoseLostByRounding)
{
    constexpr double kOrigin = 1e16;
    const auto instance = Load({Node(kParent), Node(kChild)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(kOrigin)));
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(1)));
    const auto rejected = Run(Attach{.Node = child, .Origin = parent});
    EXPECT_EQ(rejected.Kind, OutcomeKind::kFailed);
    EXPECT_EQ(rejected.Report.Failure, ecs::MakeEcsError(ecs::EcsError::kScenePoseUnrepresentable));
    EXPECT_FALSE(Spatial(child).Origin);
    EXPECT_EQ(Spatial(child).Local, Pose(1));
    EXPECT_EQ(WorldPose(child), Pose(1));
}

TEST_F(Hierarchy, AttachSolvesForExactWorldPoseBeforeReusingPriorLocal)
{
    constexpr double kCoordinate = 1e16;
    constexpr double kOrigin = 100;
    const auto instance = Load({Node(kParent), Node(kChild)});
    const auto origin = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    ASSERT_TRUE(Graph().SetLocalTransform(origin, Pose(kOrigin)));
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(kCoordinate)));
    ASSERT_EQ(Run(Attach{.Node = child, .Origin = origin}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Spatial(child).Local, Pose(kCoordinate - kOrigin));
    EXPECT_EQ(WorldPose(child), Pose(kCoordinate));
}

TEST_F(Hierarchy, PassiveDetachWaitsUntilWorldPoseSurvivesRounding)
{
    constexpr double kOrigin = 1e16;
    const auto owner = Load({Node(kParent), Node(kChild, kParent)});
    const auto targetScene = Load({Node(kOther)});
    const auto parent = Find(owner, kParent);
    const auto child = Find(owner, kChild);
    const auto target = Find(targetScene, kOther);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(kOrigin)));
    ASSERT_EQ(Run(Attach{.Node = child, .Origin = target, .Local = Pose(1)}).Kind, OutcomeKind::kSucceeded);
    const auto unloaded = Run(Unload{targetScene});
    ASSERT_EQ(unloaded.Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(WorldPose(child), Pose(1));
    ASSERT_EQ(unloaded.Report.FollowerFallbacks.size(), 1U);
    EXPECT_EQ(unloaded.Report.FollowerFallbacks.front().Node, child);
    EXPECT_EQ(unloaded.Report.FollowerFallbacks.front().Reason, TransformFallbackReason::kUnrepresentable);
    ASSERT_TRUE(Graph().SetLocalTransform(child, Pose(3)));
    ASSERT_TRUE(Graph().Flush());
    EXPECT_EQ(WorldPose(child), Pose(3));
    EXPECT_EQ(Spatial(child).Local, Pose(3));
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(4)));
    ASSERT_TRUE(Graph().Flush());
    EXPECT_EQ(WorldPose(child), Pose(3));
    EXPECT_EQ(Spatial(child).Local, Pose(-1));
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(6)));
    EXPECT_EQ(WorldPose(child), Pose(5));
}

TEST_F(Hierarchy, EquivalentNearlySingularOriginsPreserveThePriorLocal)
{
    const auto instance = Load({Node(kParent), Node(kChild, kParent), Node(kOther)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    const auto origin = Find(instance, kOther);
    AffineTransform matrix;
    matrix.Elements.at(4) = 1;
    matrix.Elements.at(5) = 1e-15;
    ASSERT_TRUE(Graph().SetLocalTransform(parent, matrix));
    ASSERT_TRUE(Graph().SetLocalTransform(origin, matrix));
    ASSERT_EQ(Run(Attach{.Node = child, .Origin = origin}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Spatial(child).Origin, origin);
    EXPECT_EQ(Spatial(child).Local, AffineTransform{});
    EXPECT_EQ(WorldPose(child), matrix);
}

TEST_F(Hierarchy, NearlySingularOriginCanRequireANewLocal)
{
    constexpr double kSmallAxis = 0x1p-50;
    const auto instance = Load({Node(kParent), Node(kChild)});
    const auto origin = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    auto basis = Pose(0, 1, kSmallAxis);
    basis.Elements.at(4) = 1;
    auto world = Pose(4, 1, 2 * kSmallAxis);
    world.Elements.at(4) = 3;
    ASSERT_TRUE(Graph().SetLocalTransform(origin, basis));
    ASSERT_TRUE(Graph().SetLocalTransform(child, world));
    ASSERT_EQ(Run(Attach{.Node = child, .Origin = origin}).Kind, OutcomeKind::kSucceeded);
    auto local = Pose(4, 1, 2);
    local.Elements.at(4) = 1;
    EXPECT_EQ(Spatial(child).Local, local);
    EXPECT_EQ(WorldPose(child), world);
}

TEST_F(Hierarchy, MovingNamedNodesCannotOverwriteTheDestinationNameIndex)
{
    for (const bool transfer : {false, true})
    {
        SCOPED_TRACE(transfer);
        auto movingRecipe = Node(kChild, kParent);
        auto occupiedRecipe = Node(kLeaf, kOther);
        constexpr const char* kName = "Engine";
        movingRecipe.Name = kName;
        occupiedRecipe.Name = kName;
        const auto source = Load({Node(kParent), movingRecipe, Node(kOther), occupiedRecipe});
        const auto destination = transfer ? Load({Node(kOther), occupiedRecipe}) : source;
        const auto oldParent = Find(source, kParent);
        const auto newParent = Find(destination, kOther);
        const auto moving = Find(source, kChild);
        const auto occupied = Find(destination, kLeaf);
        const auto nativeMoving = Native().entity(moving.Entity);
        nativeMoving.set_name(kName);
        const auto nativeOccupied = Native().entity(occupied.Entity);
        nativeOccupied.set_name(kName);
        if (transfer)
        {
            nativeOccupied.disable();
            ASSERT_TRUE(nativeOccupied.has(EcsDisabled));
        }
        const auto lookup = [&](EntityRef scope) { return ecs_lookup_child(Native().c_ptr(), scope.Entity, kName); };
        ASSERT_EQ(lookup(oldParent), moving.Entity);
        ASSERT_EQ(lookup(newParent), occupied.Entity);
        ASSERT_TRUE(Graph().SetLocalTransform(oldParent, Pose(7, 2, 3)));
        ASSERT_TRUE(Graph().SetLocalTransform(newParent, Pose(21)));
        const auto before = WorldPose(moving);
        int notifications{};
        const auto listener = Graph().Subscribe(SceneListener{[&](const SceneChange&) noexcept { ++notifications; }});
        ASSERT_TRUE(listener);
        const SceneCommand request = transfer ? SceneCommand(Transfer{.Root = moving, .NewParent = newParent})
                                              : SceneCommand(Reparent{.Node = moving, .Parent = newParent});
        ASSERT_EQ(Run(request).Kind, OutcomeKind::kFailed);
        EXPECT_EQ(notifications, 0);
        EXPECT_EQ(nativeMoving.parent().id(), oldParent.Entity);
        EXPECT_EQ(lookup(oldParent), moving.Entity);
        EXPECT_EQ(lookup(newParent), occupied.Entity);
        EXPECT_EQ(Find(source, kChild), moving);
        EXPECT_EQ(Find(destination, kLeaf), occupied);
        EXPECT_EQ(WorldPose(moving), before);

        nativeMoving.set_name("SpareEngine");
        ASSERT_EQ(Run(request).Kind, OutcomeKind::kSucceeded);
        EXPECT_EQ(notifications, 1);
        EXPECT_EQ(lookup(newParent), occupied.Entity);
        EXPECT_EQ(ecs_lookup_child(Native().c_ptr(), newParent.Entity, "SpareEngine"), moving.Entity);
        EXPECT_EQ(WorldPose(moving), before);
    }
}

TEST_F(Hierarchy, NumericNativeNameCannotBypassSiblingCollision)
{
    const auto numericTarget = Native().entity();
    const std::string name = "#" + std::to_string(numericTarget.id());
    const auto instance = Load({Node(kParent), Node(kChild, kParent), Node(kOther), Node(kLeaf, kOther)});
    const auto oldParent = Find(instance, kParent);
    const auto newParent = Find(instance, kOther);
    const auto moving = Find(instance, kChild);
    const auto occupied = Find(instance, kLeaf);
    Native().entity(moving.Entity).set_name(name.c_str());
    Native().entity(occupied.Entity).set_name(name.c_str());
    const auto rejected = Run(Reparent{.Node = moving, .Parent = newParent});
    ASSERT_EQ(rejected.Kind, OutcomeKind::kFailed);

    // 释放同号原生实体后，查找应命中各父级原来的字面名称。
    numericTarget.destruct();
    EXPECT_EQ(ecs_lookup_child(Native().c_ptr(), oldParent.Entity, name.c_str()), moving.Entity);
    EXPECT_EQ(ecs_lookup_child(Native().c_ptr(), newParent.Entity, name.c_str()), occupied.Entity);
}

TEST_F(Hierarchy, UnchangedReferencePreservesLocalAxesHiddenByZeroScale)
{
    const auto instance = Load({Node(kParent), Node(kChild, kParent)});
    const auto parent = Find(instance, kParent);
    const auto child = Find(instance, kChild);
    ASSERT_TRUE(Graph().SetLocalTransform(parent, Pose(4, 0, 2)));
    const auto local = Pose(3, 7, 5);
    ASSERT_TRUE(Graph().SetLocalTransform(child, local));
    ASSERT_EQ(Run(Detach{.Node = child}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Spatial(child).Local, local);
    ASSERT_EQ(Run(Attach{.Node = child, .Origin = parent}).Kind, OutcomeKind::kSucceeded);
    EXPECT_EQ(Spatial(child).Local, local);
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace pg::scene
