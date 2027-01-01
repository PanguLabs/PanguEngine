#include "../ECS/EcsHostFixture.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include "PlayInputFixture.h"
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetIdentity.h>
#include <AssetLoadHandle.h>
#include <AssetUpdate.h>
#include <AuthorProject.h>
#include <EditorAssetAccess.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <InputEvent.h>
#include <PlaySnapshot.h>
#include <PreviewBuildQueue.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <array>
#include <chrono>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace pg::asset_tools::test
{
namespace
{
constexpr AssetId kRoot{.Low = 0x1000};
constexpr AssetId kPrefab{.Low = 0x2000};
constexpr ProductId kMesh{.Asset = {.Low = 0x4000}};
constexpr ProductId kDefault{.Asset = {.Low = 0x5000}};
constexpr ProductId kTile{.Asset = {.Low = 0x5001}};
constexpr ProductId kMaterial{.Asset = {.Low = 0x6001}};
constexpr std::string_view kPolicy = R"({
 "version":1,"mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
 "owners":[{"id":"game","domain":"Project"}],
 "initialMappings":[{"id":"00000000000000000000000000003001","priority":-5},
 {"id":"00000000000000000000000000003000","priority":9}],
 "cook":{"roots":[]},
 "renderDefaults":{"consumers":["baseColor"],"overrides":{"baseColor":"00000000000000000000000000005000"},
 "optionalTextures":["00000000000000000000000000005001"]}})";

struct PlaySnapshot : AssetWorkspace
{
    editor::SceneWorkspace Workspace{scene::BuiltinSceneSchema()};
    editor::EditorAssetIndex Index;
    Access Assets;
    editor::PreviewResult Proposal;
    editor::ScenePlaySession Session;
    engine::EngineHost Host;
    engine::HostOperationReport Operation;

protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const auto& project = WorkspaceRoot();
        const auto root = project / "Assets";
        ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(root));
        WriteAssetFixture(root / "Input/Second.input", ReplaceFixtureValue(kInputDocument, "3000", "3001"));
        WriteAssetFixture(
            root / "Materials/tile.material",
            R"({"version":1,"asset":"00000000000000000000000000006001","baseColorTexture":{"asset":"00000000000000000000000000005001","load":"Soft"}})");
        WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000001'\n");
        WriteAssetFixture(project / "AssetStage.json", kPolicy);
        const auto policy = ReadAuthorProject(project / "Project.toml", project / "AssetStage.json", "Windows");
        ASSERT_TRUE(policy);
        ASSERT_TRUE(Index.RefreshAuthor(*policy));
        Workspace.BindAuthorIndex(Index);
        ASSERT_TRUE(Workspace.Register(kRoot, root / "Scenes/origin.scene", scene::DocumentKind::kScene));
        ASSERT_TRUE(Workspace.Register(kPrefab, root / "Prefabs/panel.prefab", scene::DocumentKind::kPrefab));
        Assets.Stats.Domain = 9;
        Proposal.ProjectId = policy->ProjectId();
        const std::map<ProductId, std::string> kinds{
            {kMesh, "Mesh"},
            {kDefault, "Texture"},
            {kTile, "Texture"},
            {kMaterial, "Material"},
        };
        for (const auto& [id, kind] : kinds)
        {
            const auto hash = std::string(64, 'a');
            Proposal.Products[id] = {.InputHash = hash, .ContentHash = hash};
            Assets.States[id] = {
                .Kind = kind,
                .Batch = "a",
                .InputHash = hash,
                .ContentHash = hash,
                .Accepted = true,
                .Failures = {},
                .Dependencies = {},
            };
        }
        Assets.States.at(kMaterial).Dependencies.push_back({.Id = kTile, .Kind = "Texture", .Soft = true});
        Assets.RecordPublication(Index, Proposal);
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, Operation));
        scene::SceneReport report;
        ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, report));
    }
    void TearDown() override
    {
        EXPECT_TRUE(Session.ClosePreview(Operation));
        EXPECT_TRUE(Host.BeginShutdown(Operation));
        EXPECT_TRUE(Host.TryFinishShutdown(Operation));
    }
    [[nodiscard]] auto Prepare(editor::PlayPolicy policy = editor::PlayPolicy::kStrict)
    {
        return editor::PreparePlay(Workspace, kRoot, Index, Assets, policy);
    }
};

TEST_F(PlaySnapshot, NoMixedBatch)
{
    ASSERT_TRUE(Prepare());
    const auto fallback = editor::PlayPolicy::kAllowFallback;
    asset::LoadReport missing;
    missing.Id = editor::RuntimeProduct(kTile);
    missing.Stage = asset::LoadStage::kRead;
    missing.Failure = asset::MakeAssetError(asset::AssetError::kReadFailed);
    Assets.Stats.Failures.push_back(missing);
    const auto strict = Prepare();
    const auto optionalOnly = Prepare(fallback);
    EXPECT_FALSE(strict);
    ASSERT_TRUE(optionalOnly);
    EXPECT_TRUE(optionalOnly->Dependencies.contains(kDefault));
    EXPECT_EQ(optionalOnly->Missing.size(), 1U);
    // 纹理上传失败，旧来源可重开。要求新版纹理的材质不能借助可选策略蒙混过关。
    Assets.Stats.Failures.clear();
    Proposal.Products.at(kTile).InputHash = std::string(64, 'b');
    Assets.RecordPublication(Index, Proposal);
    Assets.States.at(kTile).Failures.push_back({
        .Stage = asset::UpdateStage::kPrepare,
        .Cause = asset::MakeAssetError(asset::AssetError::kReadFailed),
        .Chain = {editor::RuntimeProduct(kMaterial), editor::RuntimeProduct(kTile)},
    });
    const auto requiredNewMaterial = Prepare(fallback);
    EXPECT_FALSE(requiredNewMaterial);
    EXPECT_FALSE(Session.HasPlay());
    Assets.States.at(kTile).InputHash = Proposal.Products.at(kTile).InputHash;
    Assets.States.at(kTile).Batch = "b";
    Assets.States.at(kDefault).Accepted = false;
    EXPECT_TRUE(Prepare());
    Assets.States.at(kTile).Kind = "Mesh";
    EXPECT_FALSE(Prepare(fallback));
}

TEST_F(PlaySnapshot, ColdFallback)
{
    constexpr auto kFallback = editor::PlayPolicy::kAllowFallback;
    const auto cold = Prepare(kFallback);
    ASSERT_TRUE(cold);
    ASSERT_TRUE(cold->Missing.empty());
    const auto actual = editor::RuntimeProduct(kTile);
    asset::LoadReport missing;
    missing.Id = actual;
    missing.Stage = asset::LoadStage::kRead;
    missing.Failure = asset::MakeAssetError(asset::AssetError::kReadFailed);
    Assets.Stats.Failures.push_back(missing);
    const auto confirm = [&](const auto& ids)
    {
        std::string diagnostic;
        return editor::ConfirmPlayFallbacks(Workspace, kRoot, Index, Assets, *cold, ids, diagnostic);
    };
    const std::array used{actual};
    EXPECT_TRUE(Prepare(kFallback));
    EXPECT_TRUE(confirm(used));
    EXPECT_FALSE(confirm(std::array{actual, editor::RuntimeProduct(kMesh)}));
    const auto color = WorkspaceRoot() / "Assets/Textures/brick.png";
    WriteAssetFixture(color, "edit");
    EXPECT_FALSE(Prepare(kFallback));
    EXPECT_FALSE(confirm(used));
    WriteAssetFixture(color, "BBBB");
    EXPECT_TRUE(confirm(used));
    Proposal.Products.at(kDefault).InputHash = std::string(64, 'c');
    Assets.RecordPublication(Index, Proposal);
    EXPECT_FALSE(Prepare(kFallback));
    EXPECT_FALSE(confirm(used));
    Assets.States.at(kDefault).InputHash = Proposal.Products.at(kDefault).InputHash;
    EXPECT_TRUE(confirm(used));
    WriteAssetFixture(WorkspaceRoot() / "AssetStage.json", ReplaceFixtureValue(kPolicy, "5001", "5002"));
    EXPECT_FALSE(Prepare(kFallback));
    EXPECT_FALSE(confirm(used));
    EXPECT_FALSE(Session.HasPlay());
}

TEST_F(PlaySnapshot, RestartBoundary)
{
    auto first = Prepare();
    ASSERT_TRUE(first);
    ASSERT_EQ(first->Input.InitialMappings.size(), 2U);
    EXPECT_EQ(first->Input.InitialMappings.front().Id.Bytes.back(), 1U);
    EXPECT_EQ(first->Input.InitialMappings.front().Priority, -5);
    EXPECT_EQ(first->Input.InitialMappings.back().Priority, 9);
    ASSERT_TRUE(Session.RequestPlay(std::move(first->Recipe), first->Revision));
    scene::SceneReport report;
    ASSERT_TRUE(Session.PumpPlay(report));
    const auto world = report.World;
    const auto add = [&](AssetId id)
    {
        ASSERT_TRUE(Workspace.Apply(
            {.Document = id,
             .Operations = {{.Document = id,
                             .Change = editor::RestoreNode{
                                 .Node = {.Id = {.Low = 55}, .Name = "New", .Parent = {}, .Components = {}}}}}}));
        ASSERT_TRUE(Workspace.Save(id));
    };
    ASSERT_NO_FATAL_FAILURE(add(kRoot));
    ASSERT_NO_FATAL_FAILURE(add(kPrefab));
    WriteAssetFixture(WorkspaceRoot() / "Assets/Input/Gameplay.input",
                      ReplaceFixtureValue(kInputDocument, "Keyboard.W", "Keyboard.E"));
    const scene::ResolvedTarget root{.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 55}}};
    const scene::ResolvedTarget prefab{
        .Instance = {},
        .Object = {.Placements = {{.Low = 0x1020}}, .Node = {.Low = 55}},
    };
    EXPECT_FALSE(Session.FindPlay(root));
    EXPECT_FALSE(Session.FindPlay(prefab));
    ASSERT_FALSE(first->Input.Mappings.empty());
    EXPECT_EQ(std::get<input::PhysicalKey>(first->Input.Mappings.front().Bindings.front().Control),
              input::PhysicalKey::kW);
    ASSERT_TRUE(Session.StopPlay(Operation));
    auto next = Prepare();
    ASSERT_TRUE(next);
    EXPECT_EQ(std::get<input::PhysicalKey>(next->Input.Mappings.front().Bindings.front().Control),
              input::PhysicalKey::kE);
    ASSERT_TRUE(Session.RequestPlay(std::move(next->Recipe), next->Revision));
    ASSERT_TRUE(Session.PumpPlay(report));
    EXPECT_NE(world, report.World);
    EXPECT_TRUE(Session.FindPlay(root));
    EXPECT_TRUE(Session.FindPlay(prefab));
}

TEST_F(PlaySnapshot, ChangedBeforePump)
{
    auto prepared = Prepare();
    ASSERT_TRUE(prepared);
    ASSERT_TRUE(Session.RequestPlay(std::move(prepared->Recipe), prepared->Revision));
    ASSERT_TRUE(Workspace.Apply(
        {.Document = kRoot,
         .Operations = {{.Document = kRoot,
                         .Change = editor::RestoreNode{
                             .Node = {.Id = {.Low = 55}, .Name = "Edit", .Parent = {}, .Components = {}}}}}}));
    scene::SceneReport report;
    EXPECT_FALSE(Session.PumpPlay(report));
    EXPECT_FALSE(Session.HasPlay());
    EXPECT_FALSE(report.World.IsValid());
}

TEST_F(PlaySnapshot, ChangedInputs)
{
    Assets.Stats.Domain++;
    EXPECT_FALSE(Prepare());
    Assets.Stats.Domain--;
    Assets.States.at(kMaterial).Dependencies.front().Id = kDefault;
    EXPECT_FALSE(Prepare());
    Assets.States.at(kMaterial).Dependencies.front().Id = kTile;
    Assets.States.at(kTile).ContentHash.clear();
    EXPECT_FALSE(Prepare());
    Assets.States.at(kTile).ContentHash = Proposal.Products.at(kTile).ContentHash;
    Proposal.Products.erase(kTile);
    Assets.RecordPublication(Index, Proposal);
    EXPECT_FALSE(Prepare(editor::PlayPolicy::kAllowFallback));
    Proposal.Products[kTile] = {
        .InputHash = Assets.States.at(kTile).InputHash,
        .ContentHash = Assets.States.at(kTile).ContentHash,
    };
    Assets.RecordPublication(Index, Proposal);
    const auto root = WorkspaceRoot() / "Assets";
    WriteAssetFixture(root / "Textures/brick.png", "xxxx");
    EXPECT_TRUE(Prepare());
    WriteAssetFixture(root / "Textures/tile.png", "xxxx");
    EXPECT_FALSE(Prepare(editor::PlayPolicy::kAllowFallback));
    WriteAssetFixture(root / "Textures/tile.png", "TTTT");
    EXPECT_TRUE(Prepare());
    WriteAssetFixture(root / "Input/Gameplay.input", ReplaceFixtureValue(kInputDocument, "3000", "3002"));
    EXPECT_FALSE(Prepare(editor::PlayPolicy::kAllowFallback));
}
} // namespace
} // namespace pg::asset_tools::test

namespace pg::input::test::play_fixture
{
namespace
{
TEST_F(PlayInput, AuthorSources)
{
    using asset_tools::test::ReplaceFixtureValue;
    using asset_tools::test::WriteAssetFixture;
    const auto project = Project.Directory / "Author";
    const auto inputFile = project / "Assets/Door.input";
    const auto sceneFile = project / "Assets/Test.scene";
    const auto original = ReplaceFixtureValue(asset_tools::test::kInputDocument, "Gameplay.Jump", "game.interact");
    const auto source = ReplaceFixtureValue(original, "Keyboard.W", "Keyboard.E");
    WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000011'\n");
    WriteAssetFixture(
        project / "AssetStage.json",
        R"({"version":1,"mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
       "owners":[{"id":"game","domain":"Project"}],"initialMappings":[{"id":"00000000000000000000000000003000","priority":11}],"cook":{"roots":[]}})");
    WriteAssetFixture(
        sceneFile,
        R"({"version":2,"kind":"scene","asset":"00000000000000000000000000000001","nodes":[],"placements":[],"overrides":[]})");
    WriteAssetFixture(inputFile, source);
    const auto policy =
        asset_tools::ReadAuthorProject(project / "Project.toml", project / "AssetStage.json", "Windows");
    ASSERT_TRUE(policy);
    editor::EditorAssetIndex index;
    ASSERT_TRUE(index.RefreshAuthor(*policy));
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    workspace.BindAuthorIndex(index);
    ASSERT_TRUE(workspace.Register(kRoot, sceneFile, scene::DocumentKind::kScene));
    asset_tools::test::Access access;
    Project.Directory = project;
    Project.AssetAccess = &access;
    editor::ScenePlaySession active;
    ASSERT_TRUE(active.OpenPreview(Host, workspace, kRoot, Report));
    ASSERT_TRUE(Play.Start(active, Report, Now)) << Play.Diagnostic();
    ASSERT_TRUE(Play.Starting());
    EXPECT_EQ(Play.Step(active, Now += 16ms), false);
    ASSERT_TRUE(Play.ConfirmStartup(active, true, {}));
    WriteAssetFixture(inputFile, ReplaceFixtureValue(source, "Keyboard.E", "Keyboard.F"));
    Send(PhysicalKey::kE, true);
    CheckStep(1, true, &active);
    Send(PhysicalKey::kE, false);
    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(active, Operation));
    ASSERT_TRUE(Play.Start(active, Report, Now)) << Play.Diagnostic();
    ASSERT_TRUE(Play.ConfirmStartup(active, true, {}));
    Send(PhysicalKey::kE, true);
    CheckStep(0, false, &active);
    Send(PhysicalKey::kF, true);
    CheckStep(1, true, &active);
    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(active, Operation));
    Play.AllowFallbackOnce();
    ASSERT_TRUE(Play.Start(active, Report, Now));
    EXPECT_FALSE(Play.ConfirmStartup(active, false, std::array{editor::RuntimeProduct(asset_tools::test::kTile)}));
    EXPECT_EQ(Play.Play().Mode(), editor::EditorPlay::State::kStopping);
    EXPECT_EQ(Play.Step(active, Now += 16ms), false);
    ASSERT_TRUE(Play.FinishStop(active, Operation));
    EXPECT_FALSE(active.HasPlay());
    EXPECT_EQ(Play.Context(), 0U);
    WriteAssetFixture(inputFile, ReplaceFixtureValue(source, "3000", "3001"));
    Play.AllowFallbackOnce();
    EXPECT_FALSE(Play.Start(active, Report, Now));
    EXPECT_EQ(Play.Context(), 0U);
    EXPECT_FALSE(active.HasPlay());
    ASSERT_TRUE(active.ClosePreview(Operation));
}
} // namespace
} // namespace pg::input::test::play_fixture
