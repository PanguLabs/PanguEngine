#include "../ECS/EcsHostFixture.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetDrop.h>
#include <AssetIdentity.h>
#include <AuthorProject.h>
#include <AuthorReferences.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleIdentity.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace pg::asset_tools::test
{
namespace
{
constexpr AssetId kRoot{.Low = 0x1000};
constexpr AssetId kPanel{.Low = 0x2000};
constexpr AssetId kBrick{.Low = 0x6000};
constexpr std::string_view kScene = "/Game/scenes/origin.scene";
constexpr std::string_view kMaterialKey = "/Game/materials/brick.material";
constexpr std::string_view kPolicy = R"({
    "version":1,
    "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
    "owners":[{"id":"game","domain":"Project"}],
    "initialMappings":[],"cook":{"roots":[]}
})";
const scene::FieldKey kMaterial{
    .Object = {.Placements = {{.Low = 0x1020}}, .Node = {.Low = 0x2001}},
    .Component = scene::kSceneRenderableComponent,
    .Field = scene::kSceneMaterialField,
};

class AssetDrop : public AssetWorkspace
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const auto& project = WorkspaceRoot();
        ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(project / "Assets"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Assets/Scenes/other.scene",
                                                  ReplaceFixtureValue(kOriginScene, "1000", "1001")));
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000001'\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "AssetStage.json", kPolicy));
        ASSERT_NO_FATAL_FAILURE(Refresh());
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, Report));
        Documents = std::make_unique<editor::SceneDocumentSession>(Host, Index, project, scene::BuiltinSceneSchema(),
                                                                   module::ModuleId{});
        ASSERT_NO_FATAL_FAILURE(Open());
    }
    void TearDown() override
    {
        if (Documents)
        {
            EXPECT_TRUE(Documents->Close());
            Documents.reset();
            EXPECT_TRUE(Host.BeginShutdown(Report));
            EXPECT_TRUE(Host.TryFinishShutdown(Report));
        }
    }
    void Refresh()
    {
        const auto project =
            ReadAuthorProject(WorkspaceRoot() / "Project.toml", WorkspaceRoot() / "AssetStage.json", "Windows");
        ASSERT_TRUE(project) << project.error().Reason;
        ASSERT_TRUE(Index.RefreshAuthor(*project));
    }
    void Open(std::string_view path = kScene)
    {
        ASSERT_EQ(Session().OpenScene(path, editor::DirtyChoice::kAsk).State, editor::EditorOpenState::kOpened);
        ASSERT_TRUE(Session().RetirePrevious());
        Session().Select(kMaterial.Object);
    }
    [[nodiscard]] editor::SceneDocumentSession& Session() { return *Documents; }
    [[nodiscard]] editor::AssetDrag StartDrag(std::string_view key = kMaterialKey)
    {
        auto drag = Session().BeginAssetDrag(key);
        EXPECT_TRUE(drag) << key;
        return std::move(drag).value_or(editor::AssetDrag{});
    }
    [[nodiscard]] bool ReferencesBrick(bool memory)
    {
        const auto uses = editor::FindAuthorUses(Index, *Session().Workspace(), kBrick);
        EXPECT_TRUE(uses);
        return uses &&
               std::ranges::any_of(*uses, [&](const editor::AuthorUse& use)
                                   { return use.Key == kScene && use.Field == kMaterial && use.Memory == memory; });
    }
    void Reject(const editor::AssetDrag& drag, const scene::FieldKey& key = kMaterial)
    {
        auto& workspace = *Session().Workspace();
        const auto revision = workspace.Revision();
        const auto historyBefore = std::pair{workspace.CanUndo(), workspace.CanRedo()};
        const auto selectionBefore = Session().Selection();
        const auto original = workspace.Read(kRoot);
        const auto result = Session().DropAsset(drag, key);
        EXPECT_FALSE(result);
        EXPECT_EQ(revision, workspace.Revision());
        EXPECT_EQ((std::pair{workspace.CanUndo(), workspace.CanRedo()}), historyBefore);
        EXPECT_EQ(Session().Selection(), selectionBefore);
        EXPECT_EQ(workspace.Read(kRoot), original);
    }

private:
    editor::EditorAssetIndex Index;
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    std::unique_ptr<editor::SceneDocumentSession> Documents;
};

TEST_F(AssetDrop, Placement1020)
{
    auto& session = Session();
    auto& workspace = *session.Workspace();
    const auto original = workspace.Read(kRoot);
    const auto prefabBefore = workspace.Read(kPanel);
    ASSERT_TRUE(original);
    ASSERT_TRUE(prefabBefore);
    const auto drag = StartDrag();
    const auto result = session.DropAsset(drag, kMaterial);
    ASSERT_TRUE(result);
    const auto modified = workspace.Read(kRoot);
    ASSERT_TRUE(modified);
    ASSERT_EQ(modified->Overrides.size(), 1U);
    EXPECT_EQ(std::get<std::string>(modified->Overrides.front().OriginalValue.Data),
              R"({"asset":"00000000000000000000000000006000","subId":0})");
    EXPECT_EQ(workspace.Read(kPanel), prefabBefore);
    EXPECT_FALSE(workspace.IsDirty(kPanel));
    EXPECT_TRUE(ReferencesBrick(true));
    EXPECT_FALSE(ReferencesBrick(false));
    ASSERT_TRUE(workspace.Undo());
    EXPECT_EQ(workspace.Read(kRoot), original);
    EXPECT_FALSE(workspace.CanUndo());
    EXPECT_TRUE(workspace.CanRedo());
    EXPECT_FALSE(ReferencesBrick(true));
    Reject(drag);
    // 同一主产品的原始 JSON 省略了 subId，不能写出冗余覆盖或截断重做。
    const auto tile = StartDrag("/Game/materials/tile.material");
    const auto revision = workspace.Revision();
    ASSERT_TRUE(session.DropAsset(tile, kMaterial));
    EXPECT_EQ(workspace.Revision(), revision);
    ASSERT_TRUE(workspace.Redo());
    EXPECT_EQ(workspace.Read(kRoot), modified);
    EXPECT_TRUE(ReferencesBrick(true));
    ASSERT_TRUE(session.Save());
    ASSERT_TRUE(session.Close());
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_NO_FATAL_FAILURE(Open());
    EXPECT_EQ(session.Workspace()->Read(kRoot), modified);
    EXPECT_EQ(session.Workspace()->Read(kPanel), prefabBefore);
    EXPECT_TRUE(ReferencesBrick(false));
}

TEST_F(AssetDrop, InheritedMaterial)
{
    auto& workspace = *Session().Workspace();
    const editor::RestoreInheritance inherit{.Key = kMaterial};
    ASSERT_TRUE(workspace.Apply({.Document = kRoot, .Operations = {{.Document = kRoot, .Change = inherit}}}));
    const auto original = workspace.Read(kRoot);
    ASSERT_TRUE(original);
    ASSERT_TRUE(original->Overrides.empty());
    const auto revision = workspace.Revision();
    ASSERT_TRUE(Session().DropAsset(StartDrag(), kMaterial));
    EXPECT_EQ(workspace.Revision(), revision);
    ASSERT_TRUE(Session().DropAsset(StartDrag("/Game/materials/tile.material"), kMaterial));
    EXPECT_EQ(workspace.Revision(), revision + 1);
    const auto edited = workspace.Read(kRoot);
    ASSERT_TRUE(edited);
    ASSERT_EQ(edited->Overrides.size(), 1U);
    EXPECT_EQ(edited->Overrides.front().TopPlacement, kMaterial.Object.Placements.front());
    EXPECT_FALSE(workspace.IsDirty(kPanel));
    ASSERT_TRUE(workspace.Undo());
    EXPECT_EQ(workspace.Read(kRoot), original);
}

TEST_F(AssetDrop, ChangedTarget)
{
    const auto beforeSave = StartDrag();
    ASSERT_TRUE(Session().Save());
    Reject(beforeSave);
    const auto beforeExternal = StartDrag();
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Assets/Prefabs/panel.prefab",
                                              ReplaceFixtureValue(kOriginPanel, "2001", "2002")));
    Reject(beforeExternal);
}

TEST_F(AssetDrop, ChangedIntermediatePrefab)
{
    constexpr std::string_view kWrapper = R"({"version":2,"kind":"prefab",
        "asset":"00000000000000000000000000002100","nodes":[],
        "placements":[{"id":"00000000000000000000000000002110","asset":"00000000000000000000000000002000",
        "kind":"prefab","parent":null}],"overrides":[]})";
    const auto wrapper = WorkspaceRoot() / "Assets/Prefabs/wrapper.prefab";
    auto& session = Session();
    ASSERT_TRUE(session.Close());
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(wrapper, kWrapper));
    const auto nested = ReplaceFixtureValue(ReplaceFixtureValue(kOriginScene, "2000", "2100"), R"("placements":[])",
                                            R"("placements":["00000000000000000000000000002110"])");
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Assets/Scenes/origin.scene", nested));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_NO_FATAL_FAILURE(Open());
    auto key = kMaterial;
    key.Object.Placements.push_back({.Low = 0x2110});
    session.Select(key.Object);
    auto& workspace = *session.Workspace();
    ASSERT_TRUE(session.DropAsset(StartDrag(), key));
    const auto edited = workspace.Read(kRoot);
    ASSERT_TRUE(edited);
    ASSERT_TRUE(workspace.Undo());
    ASSERT_TRUE(workspace.CanRedo());
    // 根场景和最终节点所属的 panel 均未变，只有中间放置的源换号，索引仍是拖动开始时的快照。
    const auto drag = StartDrag();
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(wrapper, ReplaceFixtureValue(kWrapper, "2100", "2101")));
    Reject(drag, key);
    ASSERT_TRUE(workspace.Redo());
    EXPECT_EQ(workspace.Read(kRoot), edited);
}

TEST_F(AssetDrop, UnverifiedDomain)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        WorkspaceRoot() / "AssetStage.json",
        ReplaceFixtureValue(kPolicy, R"("version":1)", R"("version":1,"requiredExternal":["extra"])")));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    const auto result = Session().DropAsset(StartDrag(), kMaterial);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().Reason, editor::EditErrorReason::kAssetDomain);
    EXPECT_FALSE(Session().Workspace()->CanUndo());
}

TEST_F(AssetDrop, RejectedDrag)
{
    auto& session = Session();
    const auto brick = StartDrag();
    Reject(StartDrag("/Game/meshes/wall.gltf"));
    auto invalid = brick;
    invalid.Product.Asset = {};
    Reject(invalid);
    invalid = brick;
    invalid.Product.SubId = 1;
    Reject(invalid);
    invalid = brick;
    invalid.Domain = AssetDomain::kEngine;
    Reject(invalid);
    auto wrong = kMaterial;
    wrong.Component = scene::kSceneSpatialComponent;
    Reject(brick, wrong);
    session.Select(std::nullopt);
    Reject(brick);
    ASSERT_NO_FATAL_FAILURE(Open("/Game/scenes/other.scene"));
    ASSERT_NO_FATAL_FAILURE(Open());
    Reject(brick);
    const auto stale = StartDrag();
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        WorkspaceRoot() / "Assets/Materials/brick.material",
        R"({"version":1,"asset":"00000000000000000000000000006002","baseColorTexture":"00000000000000000000000000005000"})"));
    Reject(stale);
    ASSERT_NO_FATAL_FAILURE(Refresh());
    Reject(stale);
    ASSERT_TRUE(session.Close());
    ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(WorkspaceRoot() / "Other"));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(WorkspaceRoot() / "AssetStage.json", ReplaceFixtureValue(kPolicy, "Assets", "Other")));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_NO_FATAL_FAILURE(Open());
    Reject(StartDrag());
}
} // namespace
} // namespace pg::asset_tools::test
