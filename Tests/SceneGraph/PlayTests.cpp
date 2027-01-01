#include "../ECS/EcsHostFixture.h"

#include <EcsError.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleError.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneTransform.h>
#include <SceneWorkspace.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace scene;

constexpr AssetId kDock{.Low = 0x100};
constexpr AssetId kShip{.Low = 0x200};
constexpr AssetId kEngine{.Low = 0x300};
constexpr AssetId kSeparate{.Low = 0x400};
constexpr NodeId kWall{.Low = 0x301};
constexpr NodeId kReplacement{.Low = 0x302};
constexpr NodeId kPier{.Low = 0x401};
constexpr NodeId kCrane{.Low = 0x402};
constexpr NodeId kGate{.Low = 0x403};
constexpr PlacementId kLeft{.Low = 0x110};
constexpr PlacementId kRight{.Low = 0x120};
constexpr PlacementId kNested{.Low = 0x210};
constexpr PlacementId kAnnex{.Low = 0x130};
constexpr PlacementId kSecondAnnex{.Low = 0x140};
constexpr PlacementId kUnlinkedAnnex{.Low = 0x150};
constexpr std::size_t kHeight = 13;

const ResolvedTarget kLeftWall{.Instance = {}, .Object = {.Placements = {kLeft, kNested}, .Node = kWall}};
const ResolvedTarget kRightWall{.Instance = {}, .Object = {.Placements = {kRight, kNested}, .Node = kWall}};
const ResolvedTarget kDockNode{.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 0x101}}};
const ResolvedTarget kAnnexPier{.Instance = {kAnnex}, .Object = {.Placements = {}, .Node = kPier}};
const auto kDockingAssets = std::filesystem::path{__FILE__}.parent_path() / "Fixtures/Docking/Assets";
const auto kEngineFile = kDockingAssets / "Prefabs/engine.prefab";
const FieldKey kWallTransform{
    .Object = {.Placements = {}, .Node = kWall},
    .Component = kSceneSpatialComponent,
    .Field = kSceneLocalTransformField,
};
const FieldKey kLeftWallMaterial{
    .Object = kLeftWall.Object,
    .Component = kSceneRenderableComponent,
    .Field = kSceneMaterialField,
};

// NOLINTBEGIN(bugprone-unchecked-optional-access) GoogleTest 的致命断言先验证访问结果。
class Play : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(EditWorkspace.Register(kDock, kDockingAssets / "Scenes/dock.scene"));
        ASSERT_TRUE(EditWorkspace.Register(kShip, kDockingAssets / "Prefabs/ship.prefab"));
        ASSERT_TRUE(EditWorkspace.Register(kEngine, kEngineFile));
        ASSERT_TRUE(ecs::test::StartEcsHost(TestHost, OperationReport));
    }

    void TearDown() override
    {
        EXPECT_TRUE(PlaySession.ClosePreview(OperationReport));
        EXPECT_TRUE(TestHost.BeginShutdown(OperationReport));
        EXPECT_TRUE(TestHost.TryFinishShutdown(OperationReport));
    }

    void MoveWall()
    {
        ASSERT_TRUE(EditWorkspace.Apply(
            {.Document = kEngine,
             .Operations = {{.Document = kEngine,
                             .Change = SetField{
                                 .Key = kWallTransform,
                                 .Value = {.Type = kSceneAffineType, .Data = "[1,0,0,0,0,1,0,0,0,0,1,0,0,5,0,1]"},
                             }}}}));
    }

    static double Height(ecs::World& world, EntityRef node)
    {
        const auto transform = world.Scenes().WorldTransform(node);
        EXPECT_TRUE(transform);
        return transform ? transform->Elements.at(kHeight) : 0.0;
    }

    static std::string Material(ecs::World& world, EntityRef node)
    {
        world.Native().component<SceneRenderable>();
        const auto entity = world.Scenes().Resolve(node);
        const auto* renderable = entity ? entity->try_get<SceneRenderable>() : nullptr;
        EXPECT_NE(renderable, nullptr);
        return renderable != nullptr ? renderable->Material.Value : std::string{};
    }

    static std::optional<EntityRef> OptionalReference(ecs::World& world, EntityRef node)
    {
        world.Native().component<SceneReferences>();
        const auto entity = world.Scenes().Resolve(node);
        const auto* references = entity ? entity->try_get<SceneReferences>() : nullptr;
        EXPECT_NE(references, nullptr);
        return references != nullptr ? references->Nullable : std::nullopt;
    }

    void RegisterAnnex(std::vector<DocumentNode> nodes)
    {
        const auto bytes = EncodeDocument({
            .Asset = kSeparate,
            .Kind = DocumentKind::kScene,
            .Nodes = std::move(nodes),
            .Placements = {},
            .Overrides = {},
        });
        ASSERT_TRUE(bytes);
        std::ofstream output("annex.scene", std::ios::binary);
        output << *bytes;
        output.close();
        ASSERT_TRUE(output);
        ASSERT_TRUE(EditWorkspace.Register(kSeparate, "annex.scene"));
    }

    engine::EngineHost& Host() { return TestHost; }
    engine::HostOperationReport& HostReport() { return OperationReport; }
    SceneWorkspace& Workspace() { return EditWorkspace; }
    ScenePlaySession& Session() { return PlaySession; }
    SceneReport& Report() { return SceneDetails; }

private:
    engine::EngineHost TestHost;
    engine::HostOperationReport OperationReport;
    SceneWorkspace EditWorkspace{BuiltinSceneSchema()};
    ScenePlaySession PlaySession;
    SceneReport SceneDetails;
};

TEST_F(Play, UnsavedWallAndUndo)
{
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    ASSERT_TRUE(Report().Issues.empty());
    const auto left = Session().FindPreview(kLeftWall);
    const auto right = Session().FindPreview(kRightWall);
    ASSERT_TRUE(left);
    ASSERT_TRUE(right);
    EXPECT_NE(*left, *right);
    auto edit = Session().PreviewWorld().TryBorrow();
    ASSERT_TRUE(edit);
    const auto before = Height(**edit, *left);
    EXPECT_NEAR(before, 0.25, 1.e-8);

    ASSERT_NO_FATAL_FAILURE(MoveWall());
    ASSERT_TRUE(Workspace().IsDirty(kEngine));
    EXPECT_EQ(Session().FindPreview(kLeftWall), left);
    EXPECT_EQ(Session().FindPreview(kRightWall), right);
    EXPECT_NEAR(Height(**edit, *left), 5., 1.e-8);
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    const auto playNode = Session().FindPlay(kLeftWall);
    ASSERT_TRUE(playNode);
    EXPECT_NE(left->World, playNode->World);
    auto play = Session().PlayWorld().TryBorrow();
    ASSERT_TRUE(play);
    EXPECT_NEAR(Height(**play, *playNode), 5., 1.e-8);
    AffineTransform simulated;
    simulated.Elements.at(kHeight) = 19.;
    ASSERT_TRUE((*play)->Scenes().SetLocalTransform(*playNode, simulated));
    EXPECT_NEAR(Height(**play, *playNode), 19., 1.e-8);
    play->Release();
    ASSERT_TRUE(Session().StopPlay(HostReport()));
    EXPECT_NEAR(Height(**edit, *left), 5., 1.e-8);

    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Session().FindPreview(kLeftWall), left);
    EXPECT_NEAR(Height(**edit, *left), before, 1.e-8);
    EXPECT_FALSE(Workspace().IsDirty(kEngine));
}

TEST_F(Play, ReadAtUse)
{
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    const auto retired = Session().FindPreview(kLeftWall);
    ASSERT_TRUE(retired);
    // 关闭首次预览读入的 Prefab，使 Pump 真正读取重新提交的源版本。
    ASSERT_TRUE(Workspace().Close(kEngine));
    ASSERT_TRUE(Workspace().Register(kEngine, kEngineFile));
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_NO_FATAL_FAILURE(MoveWall());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    {
        auto play = Session().PlayWorld().TryBorrow();
        const auto wall = Session().FindPlay(kLeftWall);
        ASSERT_TRUE(play);
        ASSERT_TRUE(wall);
        EXPECT_NEAR(Height(**play, *wall), 5., 1.e-8);
    }
    ASSERT_TRUE(Session().StopPlay(HostReport()));

    const auto input = Workspace().Read(kEngine);
    ASSERT_TRUE(input);
    ASSERT_TRUE(Session().RequestPlay());
    auto replacement = input->Nodes.front();
    replacement.Id = kReplacement;
    ASSERT_TRUE(Workspace().Apply({
        .Document = kEngine,
        .Operations =
            {
                {.Document = kEngine, .Change = DeleteNode{.Node = kWall}},
                {.Document = kEngine, .Change = RestoreNode{.Node = replacement}},
            },
    }));
    EXPECT_FALSE(Session().PumpPlay(Report()));
    EXPECT_FALSE(Session().PlayWorld().TryBorrow());
    EXPECT_EQ(Report().World, module::ScopeHandle{});
    EXPECT_TRUE(std::ranges::any_of(Report().Issues, [](const auto& issue)
                                    { return issue.Reason == ContentIssueReason::kMissingOverrideTarget; }));
    EXPECT_TRUE(std::ranges::any_of(Report().Issues, [](const auto& issue)
                                    { return issue.Reason == ContentIssueReason::kUnresolvedReference; }));
    EXPECT_FALSE(Session().FindPreview(kLeftWall));
    EXPECT_TRUE(
        Session().FindPreview({.Instance = {}, .Object = {.Placements = {kLeft, kNested}, .Node = kReplacement}}));
    EXPECT_TRUE(Session().FindPreview(kDockNode));

    ASSERT_TRUE(Workspace().Undo());
    const auto restored = Session().FindPreview(kLeftWall);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->World, retired->World);
    EXPECT_NE(restored->Serial, retired->Serial);
    const auto preview = Session().PreviewWorld().TryBorrow();
    ASSERT_TRUE(preview);
    EXPECT_FALSE((*preview)->Scenes().Resolve(*retired));
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    EXPECT_TRUE(Session().FindPlay(kLeftWall));
}

TEST_F(Play, CrossDocumentUndoKeepsPreviewIdentity)
{
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    const auto left = Session().FindPreview(kLeftWall);
    ASSERT_TRUE(left);
    auto edit = Session().PreviewWorld().TryBorrow();
    ASSERT_TRUE(edit);
    ASSERT_TRUE(Workspace().Apply({
        .Document = kDock,
        .Operations =
            {
                {.Document = kDock,
                 .Change = SetField{.Key = kLeftWallMaterial,
                                    .Value = {.Type = kSceneResourceKeyType,
                                              .Data = R"({"asset":"00000000000000000000000000006000","subId":0})"}}},
                {.Document = kEngine,
                 .Change = SetField{.Key = kWallTransform,
                                    .Value = {.Type = kSceneAffineType, .Data = "[1,0,0,0,0,1,0,0,0,0,1,0,0,5,0,1]"}}},
            },
    }));
    EXPECT_EQ(Material(**edit, *left), R"({"asset":"00000000000000000000000000006000","subId":0})");
    EXPECT_NEAR(Height(**edit, *left), 5., 1.e-8);
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Session().FindPreview(kLeftWall), left);
    EXPECT_EQ(Material(**edit, *left), R"({"asset":"00000000000000000000000000006001","subId":0})");
    EXPECT_NEAR(Height(**edit, *left), 0.25, 1.e-8);
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
}

TEST_F(Play, UnrelatedSceneStillStarts)
{
    ASSERT_NO_FATAL_FAILURE(RegisterAnnex({}));
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kEngine, .Operations = {{.Document = kEngine, .Change = DeleteNode{.Node = kWall}}}}));
    EXPECT_FALSE(Session().PreviewReport().Issues.empty());
    ASSERT_TRUE(Session().ClosePreview(HostReport()));

    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kSeparate, Report()));
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    EXPECT_TRUE(Report().Issues.empty());
}

TEST_F(Play, IndependentScenePlacement)
{
    ASSERT_NO_FATAL_FAILURE(RegisterAnnex({{.Id = kPier, .Name = "Pier", .Parent = {}, .Components = {}}}));
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    const auto dock = Session().FindPreview(kDockNode);
    ASSERT_TRUE(dock);
    ASSERT_TRUE(Workspace().Apply({
        .Document = kDock,
        .Operations =
            {
                {.Document = kDock,
                 .Change = RestorePlacement{.Placement = {.Id = kAnnex,
                                                          .Asset = kSeparate,
                                                          .Kind = PlacementKind::kScene,
                                                          .Parent = NodeId{.Low = 0x102}}}},
            },
    }));
    const auto pier = Session().FindPreview(kAnnexPier);
    ASSERT_TRUE(pier);
    const auto edit = Session().PreviewWorld().TryBorrow();
    ASSERT_TRUE(edit);
    const auto pose = (*edit)->Scenes().WorldTransform(*pier);
    ASSERT_TRUE(pose);
    constexpr std::size_t kHorizontal = 12;
    EXPECT_NEAR(pose->Elements.at(kHorizontal), -1.4, 1.e-8);
    EXPECT_EQ(Session().FindPreview(kDockNode), dock);
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Session().FindPreview(kDockNode), dock);
    EXPECT_FALSE(Session().FindPreview(kAnnexPier));
    EXPECT_FALSE((*edit)->Scenes().Resolve(*pier));
}

TEST_F(Play, NullableStaticReferencesBindWithinEachComposition)
{
    ASSERT_NO_FATAL_FAILURE(RegisterAnnex({
        {.Id = kPier,
         .Name = "Pier",
         .Parent = {},
         .Components =
             {
                 {.Id = kSceneSpatialComponent, .Fields = {}},
                 {.Id = kSceneReferenceComponent,
                  .Fields = {{.Id = kSceneNullableReferenceField,
                              .Value = {.Type = kSceneEntityReferenceType,
                                        .Data = ReferenceValue{.Kind = ReferenceKind::kNullable,
                                                               .Target = {},
                                                               .ExternalBinding = {}}}}}},
             }},
    }));
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    EditTransaction edit{.Document = kDock, .Operations = {}};
    for (const auto placement : {kAnnex, kSecondAnnex, kUnlinkedAnnex})
    {
        const DocumentPlacement source{
            .Id = placement,
            .Asset = kSeparate,
            .Kind = PlacementKind::kScene,
            .Parent = {},
        };
        edit.Operations.push_back({.Document = kDock, .Change = RestorePlacement{.Placement = source}});
    }
    const auto link = [&](PlacementId from, PlacementId to, NodeId target)
    {
        const FieldKey field{
            .Object = {.Placements = {from}, .Node = kPier},
            .Component = kSceneReferenceComponent,
            .Field = kSceneNullableReferenceField,
        };
        const ReferenceValue reference{
            .Kind = ReferenceKind::kNullable,
            .Target = ReferenceTarget{.TopPlacement = to, .Object = {.Placements = {}, .Node = target}},
            .ExternalBinding = {},
        };
        const FieldValue value{.Type = kSceneEntityReferenceType, .Data = reference};
        edit.Operations.push_back({.Document = kDock, .Change = SetField{.Key = field, .Value = value}});
    };
    link(kAnnex, kSecondAnnex, kPier);
    link(kSecondAnnex, kAnnex, kPier);
    link(kUnlinkedAnnex, kAnnex, kGate);
    ASSERT_TRUE(Workspace().Apply(edit));
    EXPECT_TRUE(Session().PreviewReport().Issues.empty());

    const ResolvedTarget later{.Instance = {kSecondAnnex}, .Object = kAnnexPier.Object};
    const ResolvedTarget unlinked{.Instance = {kUnlinkedAnnex}, .Object = kAnnexPier.Object};
    const auto firstPreview = Session().FindPreview(kAnnexPier);
    const auto laterPreview = Session().FindPreview(later);
    const auto unlinkedPreview = Session().FindPreview(unlinked);
    auto preview = Session().PreviewWorld().TryBorrow();
    ASSERT_TRUE(firstPreview && laterPreview && unlinkedPreview && preview);
    EXPECT_EQ(OptionalReference(**preview, *firstPreview), laterPreview);
    EXPECT_EQ(OptionalReference(**preview, *laterPreview), firstPreview);
    EXPECT_FALSE(OptionalReference(**preview, *unlinkedPreview));
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    const auto firstPlay = Session().FindPlay(kAnnexPier);
    const auto laterPlay = Session().FindPlay(later);
    const auto unlinkedPlay = Session().FindPlay(unlinked);
    auto play = Session().PlayWorld().TryBorrow();
    ASSERT_TRUE(firstPlay && laterPlay && unlinkedPlay && play);
    EXPECT_EQ(OptionalReference(**play, *firstPlay), laterPlay);
    EXPECT_EQ(OptionalReference(**play, *laterPlay), firstPlay);
    EXPECT_FALSE(OptionalReference(**play, *unlinkedPlay));

    auto& graph = (*play)->Scenes();
    const auto composition = Workspace().Preview(kDock);
    std::vector<InstanceBinding> another;
    ASSERT_TRUE(LoadSceneRecipe(graph, composition.Recipe, another, Report()));
    const auto other = std::ranges::find(another, later.Instance, &InstanceBinding::Placement);
    const auto otherSource = std::ranges::find(another, kAnnexPier.Instance, &InstanceBinding::Placement);
    ASSERT_NE(other, another.end());
    ASSERT_NE(otherSource, another.end());
    const auto otherPier = graph.Find(other->Instance, later.Object);
    const auto otherFrom = graph.Find(otherSource->Instance, kAnnexPier.Object);
    ASSERT_TRUE(otherPier && otherFrom);
    EXPECT_NE(otherPier, laterPlay);
    EXPECT_EQ(OptionalReference(**play, *firstPlay), laterPlay);

    const auto initial = graph.CommitAtSafePoint(Unload{.Instance = other->Instance});
    ASSERT_TRUE(initial && initial->Kind == OutcomeKind::kSucceeded);
    EXPECT_FALSE(graph.Resolve(*otherPier));
    EXPECT_EQ(OptionalReference(**play, *otherFrom), otherPier);
    ASSERT_TRUE(LoadSceneRecipe(graph, composition.Recipe, another, Report()));
    EXPECT_EQ(OptionalReference(**play, *otherFrom), otherPier);
    EXPECT_FALSE(graph.Resolve(*otherPier));
}

TEST_F(Play, AuthoringCyclePreservesPublishedPreview)
{
    const DocumentNode pier{
        .Id = kPier,
        .Name = "Pier",
        .Parent = {},
        .Components = {{.Id = kSceneSpatialComponent, .Fields = {}}},
    };
    DocumentNode crane = pier;
    crane.Id = kCrane;
    crane.Name = "Crane";
    auto gate = pier;
    gate.Id = kGate;
    gate.Name = "Gate";
    ASSERT_NO_FATAL_FAILURE(RegisterAnnex({pier, crane, gate}));
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kSeparate, Report()));
    const ResolvedTarget pierKey{.Instance = {}, .Object = {.Placements = {}, .Node = kPier}};
    const ResolvedTarget craneKey{.Instance = {}, .Object = {.Placements = {}, .Node = kCrane}};
    const ResolvedTarget gateKey{.Instance = {}, .Object = {.Placements = {}, .Node = kGate}};
    auto edit = Session().PreviewWorld().TryBorrow();
    const auto a = Session().FindPreview(pierKey);
    const auto b = Session().FindPreview(craneKey);
    const auto existingGate = Session().FindPreview(gateKey);
    ASSERT_TRUE(edit && a && b && existingGate);
    auto& graph = (*edit)->Scenes();
    const auto attached = graph.CommitAtSafePoint(Attach{.Node = *a, .Origin = *b});
    ASSERT_TRUE(attached && attached->Kind == OutcomeKind::kSucceeded);
    const auto poseA = graph.WorldTransform(*a);
    const auto poseB = graph.WorldTransform(*b);
    ASSERT_TRUE(poseA && poseB);
    std::size_t changes{};
    const auto listener = graph.Subscribe(SceneListener{[&](const SceneChange&) noexcept { ++changes; }});
    ASSERT_TRUE(listener);

    crane.Parent = kPier;
    ASSERT_TRUE(Workspace().Apply({
        .Document = kSeparate,
        .Operations =
            {
                {.Document = kSeparate, .Change = DeleteNode{.Node = kCrane}},
                {.Document = kSeparate, .Change = RestoreNode{.Node = crane}},
                {.Document = kSeparate, .Change = DeleteNode{.Node = kGate}},
            },
    }));
    EXPECT_EQ(Session().PreviewReport().Failure, ecs::MakeEcsError(ecs::EcsError::kSceneTransformCycle));
    EXPECT_EQ(changes, 0U);
    EXPECT_EQ(Session().FindPreview(craneKey), b);
    EXPECT_EQ(Session().FindPreview(gateKey), existingGate);
    EXPECT_EQ(graph.WorldTransform(*a), poseA);
    EXPECT_EQ(graph.WorldTransform(*b), poseB);
    EXPECT_TRUE(Workspace().IsDirty(kSeparate));
}

TEST_F(Play, RetirementUsesPoseBeforeAnAuthoringChange)
{
    constexpr auto kVeryLargeTransform = "[1e200,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]";
    const auto spatial = [](std::string local) -> DocumentComponent
    {
        return {
            .Id = kSceneSpatialComponent,
            .Fields = {{.Id = kSceneLocalTransformField, .Value = {.Type = kSceneAffineType, .Data = local}}},
        };
    };
    ASSERT_NO_FATAL_FAILURE(RegisterAnnex({
        {.Id = kPier, .Name = "Follower", .Parent = {}, .Components = {{.Id = kSceneSpatialComponent, .Fields = {}}}},
        {.Id = kCrane, .Name = "Ancestor", .Parent = {}, .Components = {spatial("[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]")}},
        {.Id = kGate, .Name = "Origin", .Parent = kCrane, .Components = {spatial(kVeryLargeTransform)}},
    }));
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kSeparate, Report()));
    const ResolvedTarget followerKey{.Instance = {}, .Object = {.Placements = {}, .Node = kPier}};
    const ResolvedTarget originKey{.Instance = {}, .Object = {.Placements = {}, .Node = kGate}};
    const ResolvedTarget ancestorKey{.Instance = {}, .Object = {.Placements = {}, .Node = kCrane}};
    auto edit = Session().PreviewWorld().TryBorrow();
    const auto follower = Session().FindPreview(followerKey);
    const auto origin = Session().FindPreview(originKey);
    const auto ancestor = Session().FindPreview(ancestorKey);
    ASSERT_TRUE(edit && follower && origin && ancestor);
    auto& graph = (*edit)->Scenes();
    const auto attached =
        graph.CommitAtSafePoint(Attach{.Node = *follower, .Origin = *origin, .Local = AffineTransform{}});
    ASSERT_TRUE(attached && attached->Kind == OutcomeKind::kSucceeded);
    const auto oldPose = graph.WorldTransform(*follower);
    ASSERT_TRUE(oldPose);
    ASSERT_TRUE(Workspace().Apply({
        .Document = kSeparate,
        .Operations =
            {
                {.Document = kSeparate,
                 .Change = SetField{.Key = {.Object = ancestorKey.Object,
                                            .Component = kSceneSpatialComponent,
                                            .Field = kSceneLocalTransformField},
                                    .Value = {.Type = kSceneAffineType, .Data = std::string{kVeryLargeTransform}}}},
                {.Document = kSeparate, .Change = DeleteNode{.Node = kGate}},
            },
    }));
    EXPECT_FALSE(Session().PreviewReport().Failure);
    EXPECT_FALSE(graph.Resolve(*origin));
    EXPECT_EQ(graph.WorldTransform(*follower), oldPose);
    const auto updated = graph.WorldTransform(*ancestor);
    ASSERT_TRUE(updated);
    EXPECT_DOUBLE_EQ(updated->Elements.front(), 1.e200);
}

TEST_F(Play, FailedInstanceClosesTemporaryPlayWorld)
{
    ASSERT_NO_FATAL_FAILURE(RegisterAnnex({
        {.Id = kPier,
         .Name = "Pier",
         .Parent = {},
         .Components =
             {
                 {.Id = kSceneReferenceComponent,
                  .Fields =
                      {
                          {.Id = kSceneRequiredReferenceField,
                           .Value = {.Type = kSceneEntityReferenceType,
                                     .Data = ReferenceValue{.Kind = ReferenceKind::kExternal,
                                                            .Target = {},
                                                            .ExternalBinding = "transit"}}},
                      }},
             }},
    }));
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    ASSERT_TRUE(Workspace().Apply({
        .Document = kDock,
        .Operations =
            {
                {.Document = kDock,
                 .Change = RestorePlacement{.Placement = {.Id = kAnnex,
                                                          .Asset = kSeparate,
                                                          .Kind = PlacementKind::kScene,
                                                          .Parent = NodeId{.Low = 0x102}}}},
            },
    }));
    ASSERT_TRUE(Session().FindPreview(kAnnexPier));
    ASSERT_TRUE(Session().RequestPlay());
    EXPECT_FALSE(Session().PumpPlay(Report()));
    const auto retired = Report().World;
    EXPECT_TRUE(retired.IsValid());
    EXPECT_EQ(Report().Placements, std::vector{kAnnex});
    EXPECT_FALSE(Session().PlayWorld().TryBorrow());
    EXPECT_TRUE(Workspace().IsDirty(kDock));
    ASSERT_TRUE(Workspace().Undo());
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    EXPECT_NE(Report().World, retired);
}

TEST_F(Play, BusyStopRetainsClosingWorld)
{
    ASSERT_TRUE(Session().OpenPreview(Host(), Workspace(), kDock, Report()));
    const auto preview = Session().FindPreview(kLeftWall);
    ASSERT_TRUE(preview);
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    const auto firstPlay = Session().FindPlay(kLeftWall);
    ASSERT_TRUE(firstPlay);
    const auto access = Session().PlayWorld();
    auto borrowed = access.TryBorrow();
    ASSERT_TRUE(borrowed);
    AffineTransform simulated;
    simulated.Elements.at(kHeight) = 8.0;
    ASSERT_TRUE((*borrowed)->Scenes().SetLocalTransform(*firstPlay, simulated));
    auto stopped = Session().StopPlay(HostReport());
    ASSERT_FALSE(stopped);
    EXPECT_EQ(stopped.error(), module::MakeModuleError(module::ModuleError::kBusy));
    EXPECT_FALSE(access.TryBorrow());
    EXPECT_FALSE(Session().RequestPlay());
    borrowed->Release();
    ASSERT_TRUE(Session().StopPlay(HostReport()));
    ASSERT_TRUE(Session().RequestPlay());
    ASSERT_TRUE(Session().PumpPlay(Report()));
    const auto secondPlay = Session().FindPlay(kLeftWall);
    ASSERT_TRUE(secondPlay);
    EXPECT_NE(secondPlay->World, firstPlay->World);
    const auto restarted = Session().PlayWorld().TryBorrow();
    ASSERT_TRUE(restarted);
    EXPECT_NEAR(Height(**restarted, *secondPlay), 0.25, 1.e-8);
    EXPECT_EQ(Session().FindPreview(kLeftWall), preview);
}
} // namespace
} // namespace pg::editor
// NOLINTEND(bugprone-unchecked-optional-access)
