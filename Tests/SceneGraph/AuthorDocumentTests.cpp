#include "../ECS/EcsHostFixture.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <AuthorReferences.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleIdentity.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace pg::asset_tools::test
{
namespace
{
constexpr AssetId kRoot{.Low = 0x1000};
constexpr AssetId kPanel{.Low = 0x2000};
constexpr AssetId kBrick{.Low = 0x6000};
constexpr AssetId kTile{.Low = 0x6001};
constexpr std::string_view kKey = "/Game/scenes/origin.scene";
constexpr std::string_view kOther = "/Game/scenes/other.scene";
constexpr std::string_view kBrickValue = R"({"asset":"00000000000000000000000000006000","subId":0})";
constexpr std::string_view kPolicy = R"({
    "version":1,
    "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
    "owners":[{"id":"game","domain":"Project"}],
    "initialMappings":[{"id":"00000000000000000000000000003000","priority":5}],
    "cook":{"roots":[],"defaults":["00000000000000000000000000005000"],"alwaysCookDirectories":["/Game/textures"]}
})";
const scene::FieldKey kMaterial{
    .Object = {.Placements = {{.Low = 0x1020}}, .Node = {.Low = 0x2001}},
    .Component = scene::kSceneRenderableComponent,
    .Field = scene::kSceneMaterialField,
};

[[nodiscard]] editor::Status EditMaterial(editor::SceneWorkspace& workspace, std::string_view value = kBrickValue)
{
    return workspace.Apply({
        .Document = kRoot,
        .Operations =
            {
                {
                    .Document = kRoot,
                    .Change =
                        editor::SetField{
                            .Key = kMaterial,
                            .Value =
                                {
                                    .Type = scene::kSceneResourceKeyType,
                                    .Data = std::string(value),
                                },
                        },
                },
            },
    });
}

[[nodiscard]] std::string Bytes(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

class AuthorDocument : public AssetWorkspace
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const auto& project = WorkspaceRoot();
        ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(project / "Assets"));
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000001'\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "AssetStage.json", kPolicy));
        Scene = project / "Assets/Scenes/origin.scene";
    }
    void Open(editor::SceneWorkspace& workspace) const
    {
        ASSERT_TRUE(
            workspace.Register(kPanel, WorkspaceRoot() / "Assets/Prefabs/panel.prefab", scene::DocumentKind::kPrefab));
        ASSERT_TRUE(workspace.Register(kRoot, ScenePath(), scene::DocumentKind::kScene));
        ASSERT_TRUE(workspace.Open(kRoot, ScenePath()));
    }
    void Refresh(editor::EditorAssetIndex& index) const
    {
        const auto project =
            ReadAuthorProject(WorkspaceRoot() / "Project.toml", WorkspaceRoot() / "AssetStage.json", "Windows");
        ASSERT_TRUE(project) << project.error().Reason;
        ASSERT_TRUE(index.RefreshAuthor(*project));
        ASSERT_TRUE(index.Disk().CanCheckDeletion()) << index.Disk().Issues.front().Reason;
    }
    [[nodiscard]] const fs::path& ScenePath() const { return Scene; }
    [[nodiscard]] fs::path PanelPath() const { return WorkspaceRoot() / "Assets/Prefabs/panel.prefab"; }

    void WithSession(const auto& check) const
    {
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(Scene.parent_path() / "other.scene", ReplaceFixtureValue(kOriginScene, "1000", "1001")));
        editor::EditorAssetIndex index;
        ASSERT_NO_FATAL_FAILURE(Refresh(index));
        engine::EngineHost host;
        engine::HostOperationReport report;
        ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
        {
            editor::SceneDocumentSession session(host, index, WorkspaceRoot(), scene::BuiltinSceneSchema(),
                                                 module::ModuleId{});
            EXPECT_EQ(session.OpenScene(kKey, editor::DirtyChoice::kAsk).State, editor::EditorOpenState::kOpened);
            if (auto* workspace = session.Workspace(); workspace != nullptr)
            {
                check(session, *workspace, index);
            }
            EXPECT_TRUE(session.Close());
        }
        EXPECT_TRUE(host.BeginShutdown(report));
        EXPECT_TRUE(host.TryFinishShutdown(report));
    }

private:
    fs::path Scene;
};

TEST_F(AuthorDocument, RoundTripAndConflict)
{
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(Open(workspace));
    const auto initial = workspace.Revision();
    ASSERT_TRUE(EditMaterial(workspace));
    EXPECT_EQ(workspace.Revision(), initial + 1);
    ASSERT_TRUE(workspace.Undo());
    EXPECT_FALSE(workspace.IsDirty(kRoot));
    ASSERT_TRUE(workspace.Redo());
    EXPECT_EQ(workspace.Revision(), initial + 3);
    EXPECT_FALSE(EditMaterial(workspace, R"({"asset":"bad"})"));
    EXPECT_EQ(workspace.Revision(), initial + 3);
    const auto externalBytes = ReplaceFixtureValue(kOriginScene, "6001", "6002");
    std::error_code error;
    const auto time = fs::last_write_time(ScenePath(), error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ScenePath(), externalBytes));
    fs::last_write_time(ScenePath(), time, error);
    ASSERT_FALSE(error);
    const auto saved = workspace.Save(kRoot);
    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().Reason, editor::EditErrorReason::kVersionChanged);
    EXPECT_TRUE(workspace.IsDirty(kRoot));
    EXPECT_EQ(Bytes(ScenePath()), externalBytes);
    EXPECT_TRUE(workspace.CanUndo());
    EXPECT_EQ(workspace.Revision(), initial + 3);
    const auto current = workspace.Read(kRoot);
    ASSERT_TRUE(current);
    ASSERT_EQ(current->Overrides.size(), 1U);
    EXPECT_EQ(std::get<std::string>(current->Overrides.front().OriginalValue.Data), kBrickValue);
    ASSERT_TRUE(workspace.Undo());
    ASSERT_TRUE(workspace.Redo());
}

TEST_F(AuthorDocument, SaveAndReopen)
{
    auto source = scene::DecodeDocument(kOriginScene);
    ASSERT_TRUE(source);
    source->Tags.emplace().emplace_back("Example.Precision");
    source->Nodes.push_back({
        .Id = {.Low = 1},
        .Name = "Precision",
        .Parent = {},
        .Components =
            {
                {
                    .Id = scene::kSceneSpatialComponent,
                    .Fields =
                        {
                            {
                                .Id = scene::kSceneLocalTransformField,
                                .Value =
                                    {
                                        .Type = scene::kSceneAffineType,
                                        .Data = "[1,0,0,0,0,1,0,0,0,0,1,0,0.1234567890123456789,0,0,1]",
                                    },
                            },
                        },
                },
            },
    });
    const auto bytes = scene::EncodeDocument(*source);
    ASSERT_TRUE(bytes);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ScenePath(), *bytes));
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(Open(workspace));
    ASSERT_TRUE(EditMaterial(workspace));
    ASSERT_TRUE(workspace.Save(kRoot));
    EXPECT_FALSE(workspace.IsDirty(kRoot));
    ASSERT_TRUE(workspace.Undo());
    ASSERT_TRUE(workspace.Save(kRoot));
    ASSERT_TRUE(workspace.Redo());
    ASSERT_TRUE(workspace.Save(kRoot));
    editor::SceneWorkspace reopened(scene::BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(Open(reopened));
    source->Overrides.front().OriginalValue.Data = std::string(kBrickValue);
    EXPECT_EQ(reopened.Read(kRoot), *source);
    const auto invalid = scene::DecodeDocument(ReplaceFixtureValue(kOriginScene, R"("top":)", R"("extra":0,"top":)"));
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().Path, "/overrides/0/extra");
}

TEST_F(AuthorDocument, SameBytesNewIdentity)
{
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(Open(workspace));
    ASSERT_TRUE(EditMaterial(workspace));
    std::error_code error;
    fs::rename(ScenePath(), WorkspaceRoot() / "previous", error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ScenePath(), kOriginScene));
    const auto saved = workspace.Save(kRoot);
    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().Reason, editor::EditErrorReason::kVersionChanged);
    EXPECT_TRUE(workspace.IsDirty(kRoot));
    EXPECT_EQ(Bytes(ScenePath()), kOriginScene);
}

TEST_F(AuthorDocument, RejectsInvalidIdentityAndKind)
{
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_TRUE(workspace.Register(kPanel, ScenePath(), scene::DocumentKind::kScene));
    const auto mismatch = workspace.Read(kPanel);
    ASSERT_FALSE(mismatch);
    EXPECT_EQ(mismatch.error().Reason, scene::ContentIssueReason::kAssetMismatch);
    ASSERT_TRUE(workspace.Register(kRoot, ScenePath(), scene::DocumentKind::kPrefab));
    const auto wrongKind = workspace.Read(kRoot);
    ASSERT_FALSE(wrongKind);
    EXPECT_EQ(wrongKind.error().Reason, scene::ContentIssueReason::kInvalidKind);
    EXPECT_FALSE(workspace.CanUndo());
    EXPECT_EQ(workspace.Revision(), 0U);
    EXPECT_EQ(Bytes(ScenePath()), kOriginScene);
}

TEST_F(AuthorDocument, UnverifiedProvider)
{
    const auto stage = WorkspaceRoot() / "AssetStage.json";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        stage, ReplaceFixtureValue(kPolicy, R"("version":1)", R"("version":1,"requiredExternal":["extra"])")));
    const auto project = ReadAuthorProject(WorkspaceRoot() / "Project.toml", stage, "Windows");
    ASSERT_TRUE(project);
    editor::EditorAssetIndex index;
    ASSERT_TRUE(index.RefreshAuthor(*project));
    ASSERT_FALSE(index.Disk().GlobalIssues.empty());
    EXPECT_EQ(index.Disk().GlobalIssues.front().Location, "/requiredExternal");
    const editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    EXPECT_FALSE(editor::FindAuthorUses(index, workspace, kTile));
}

TEST_F(AuthorDocument, DoubleView)
{
    editor::EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(Refresh(index));
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(Open(workspace));
    ASSERT_TRUE(EditMaterial(workspace));
    const auto references = [&](AssetId id, bool memory)
    {
        const auto uses = editor::FindAuthorUses(index, workspace, id);
        EXPECT_TRUE(uses);
        return uses && std::ranges::any_of(*uses,
                                           [&](const editor::AuthorUse& use)
                                           {
                                               return use.Key == kKey && use.Field == kMaterial &&
                                                      use.Memory == memory &&
                                                      use.Location == "/overrides/0/original/json";
                                           });
    };
    EXPECT_TRUE(references(kTile, false));
    EXPECT_TRUE(references(kBrick, true));
    EXPECT_FALSE(references(kBrick, false));
    EXPECT_FALSE(references(kTile, true));
    EXPECT_EQ(Bytes(ScenePath()), kOriginScene);
    // 从磁盘重新规划正式 Cook，不得让尚未保存的 1020 覆盖改变产品闭包。
    ASSERT_NE(index.Author(), nullptr);
    constexpr std::array kRoots{ProductId{.Asset = kRoot}};
    auto selection = index.Author()->Selection();
    selection.Roots = kRoots;
    AssetRegistry tool;
    const auto plan = PlanCook(tool.Refresh(index.Author()->Scan()), selection);
    ASSERT_TRUE(plan) << plan.error().Issue.Reason;
    EXPECT_TRUE(std::ranges::contains(plan->Products, ProductId{.Asset = kTile}, &PlannedProduct::Id));
    EXPECT_FALSE(std::ranges::contains(plan->Products, ProductId{.Asset = kBrick}, &PlannedProduct::Id));
    ASSERT_TRUE(workspace.Undo());
    EXPECT_FALSE(references(kBrick, true));
    EXPECT_TRUE(references(kTile, true));
    index.Invalidate();
    EXPECT_FALSE(editor::FindAuthorUses(index, workspace, kBrick));
}

TEST_F(AuthorDocument, PolicyAndInputs)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Assets/Textures/brick.png.meta", R"({"version":1,
        "asset":"00000000000000000000000000005000","importer":"BaseColorTexture",
        "preset":"00000000000000000000000000007001","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Assets/Texture.importpreset", R"({"version":1,
        "asset":"00000000000000000000000000007001","importer":"BaseColorTexture","settings":{"maxSize":4096}})"));
    editor::EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(Refresh(index));
    const editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    const auto contains = [&](AssetId id, editor::AuthorUseReason reason)
    {
        const auto uses = editor::FindAuthorUses(index, workspace, id);
        return uses && std::ranges::contains(*uses, reason, &editor::AuthorUse::Reason);
    };
    using enum editor::AuthorUseReason;
    EXPECT_TRUE(contains({.Low = 0x5000}, kDefaultResource));
    EXPECT_TRUE(contains({.Low = 0x5000}, kCookRule));
    EXPECT_TRUE(contains({.Low = 0x3000}, kInitialMapping));
    EXPECT_TRUE(contains({.Low = 0x7001}, kImportPreset));
    EXPECT_TRUE(contains({.Low = 0x7001}, kAuxiliaryInput));
}

TEST_F(AuthorDocument, PolicyCannotAuthorizeAnotherRoot)
{
    const auto other = WorkspaceRoot() / "Other";
    ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(other));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(WorkspaceRoot() / "AssetStage.json", ReplaceFixtureValue(kPolicy, "Assets", "Other")));
    editor::EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(Refresh(index));
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    {
        editor::SceneDocumentSession session(host, index, WorkspaceRoot(), scene::BuiltinSceneSchema(),
                                             module::ModuleId{});
        EXPECT_EQ(session.OpenScene(kKey, editor::DirtyChoice::kAsk).State, editor::EditorOpenState::kOpened);
        if (auto* workspace = session.Workspace())
        {
            EXPECT_FALSE(EditMaterial(*workspace));
            EXPECT_FALSE(workspace->Save(kRoot));
            EXPECT_FALSE(session.Save());
            EXPECT_FALSE(workspace->CanUndo());
        }
        EXPECT_TRUE(session.Close());
    }
    EXPECT_EQ(Bytes(other / "Scenes/origin.scene"), kOriginScene);
    EXPECT_TRUE(host.BeginShutdown(report));
    EXPECT_TRUE(host.TryFinishShutdown(report));
}

[[nodiscard]] editor::Status EditPanel(editor::SceneWorkspace& workspace)
{
    auto field = kMaterial;
    field.Object.Placements.clear();
    const scene::FieldValue tile{
        .Type = scene::kSceneResourceKeyType,
        .Data = R"({"asset":"00000000000000000000000000006001"})",
    };
    const editor::SetField change{.Key = field, .Value = tile};
    return workspace.Apply({.Document = kPanel, .Operations = {{.Document = kPanel, .Change = change}}});
}

TEST_F(AuthorDocument, PrefabOnlySwitch)
{
    WithSession(
        [&](editor::SceneDocumentSession& session, editor::SceneWorkspace& workspace, editor::EditorAssetIndex& index)
        {
            ASSERT_TRUE(EditPanel(workspace));
            EXPECT_FALSE(workspace.IsDirty(kRoot));
            ASSERT_TRUE(workspace.IsDirty(kPanel));
            EXPECT_TRUE(session.IsDirty());
            const auto revision = workspace.Revision();
            session.Select(kMaterial.Object);
            ASSERT_EQ(session.OpenScene(kOther, editor::DirtyChoice::kAsk).State,
                      editor::EditorOpenState::kNeedsDecision);
            EXPECT_EQ(session.OpenScene(kOther, editor::DirtyChoice::kCancel).State,
                      editor::EditorOpenState::kRetained);
            EXPECT_EQ(session.Workspace(), &workspace);
            EXPECT_EQ(session.Selection(), kMaterial.Object);
            EXPECT_EQ(workspace.Revision(), revision);
            EXPECT_TRUE(workspace.CanUndo());
            // 编辑期间同项目刷新，切换时仍需读到本次保存的 Prefab。
            ASSERT_NO_FATAL_FAILURE(Refresh(index));
            ASSERT_EQ(session.OpenScene(kOther, editor::DirtyChoice::kSave).State, editor::EditorOpenState::kOpened);
            EXPECT_EQ(Bytes(ScenePath()), kOriginScene);
            EXPECT_FALSE(workspace.IsDirty(kPanel));
            EXPECT_FALSE(session.IsDirty());
            EXPECT_NE(Bytes(PanelPath()), kOriginPanel);
            ASSERT_NE(session.Workspace(), nullptr);
            EXPECT_EQ(session.Workspace()->Read(kPanel), workspace.Read(kPanel));
        });
}

TEST_F(AuthorDocument, PrefabConflictRetainsAllEdits)
{
    WithSession(
        [&](editor::SceneDocumentSession& session, editor::SceneWorkspace& workspace, editor::EditorAssetIndex&)
        {
            ASSERT_TRUE(EditPanel(workspace));
            const auto external = ReplaceFixtureValue(kOriginPanel, "Panel", "Other");
            ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(PanelPath(), external));
            const auto failed = [&]
            {
                const auto opened = session.OpenScene(kOther, editor::DirtyChoice::kSave);
                ASSERT_TRUE(opened.EditFailure);
                if (opened.EditFailure)
                {
                    EXPECT_EQ(opened.EditFailure->Reason, editor::EditErrorReason::kVersionChanged);
                    EXPECT_EQ(opened.EditFailure->Document, kPanel);
                }
                EXPECT_EQ(session.Workspace(), &workspace);
                EXPECT_EQ(session.Key(), kKey);
                EXPECT_TRUE(workspace.IsDirty(kPanel));
                EXPECT_TRUE(workspace.CanUndo());
                EXPECT_EQ(Bytes(PanelPath()), external);
            };
            ASSERT_NO_FATAL_FAILURE(failed());
            ASSERT_TRUE(EditMaterial(workspace));
            ASSERT_EQ(session.OpenScene(kOther, editor::DirtyChoice::kAsk).State,
                      editor::EditorOpenState::kNeedsDecision);
            ASSERT_NO_FATAL_FAILURE(failed());
            EXPECT_TRUE(workspace.IsDirty(kRoot));
            EXPECT_EQ(Bytes(ScenePath()), kOriginScene);
            ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(PanelPath(), kOriginPanel));
            ASSERT_TRUE(session.Save());
            EXPECT_FALSE(workspace.IsDirty(kRoot));
            EXPECT_FALSE(workspace.IsDirty(kPanel));
            EXPECT_NE(Bytes(PanelPath()), kOriginPanel);
            EXPECT_NE(Bytes(ScenePath()), kOriginScene);
            EXPECT_EQ(session.OpenScene(kOther, editor::DirtyChoice::kAsk).State, editor::EditorOpenState::kOpened);
            ASSERT_NE(session.Workspace(), nullptr);
            EXPECT_EQ(session.Workspace()->Read(kPanel), workspace.Read(kPanel));
        });
}

TEST_F(AuthorDocument, ChangedProjectRejectsOpenWorkspace)
{
    WithSession(
        [&](editor::SceneDocumentSession& session, editor::SceneWorkspace& workspace, editor::EditorAssetIndex& index)
        {
            ASSERT_TRUE(EditPanel(workspace));
            ASSERT_TRUE(editor::FindAuthorUses(index, workspace, kTile));
            ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Project.toml",
                                                      "[project]\nid='00000000000000000000000000000002'\n"));
            ASSERT_NO_FATAL_FAILURE(Refresh(index));
            EXPECT_FALSE(editor::FindAuthorUses(index, workspace, kTile));
            EXPECT_FALSE(session.Save());
            EXPECT_TRUE(workspace.IsDirty(kPanel));
            EXPECT_EQ(Bytes(PanelPath()), kOriginPanel);
        });
}

TEST_F(AuthorDocument, MalformedReferenceIsNotAProduct)
{
    const auto malformed = ReplaceFixtureValue(kOriginScene, "6001", "zzzz");
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ScenePath(), malformed));
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(Open(workspace));
    const auto preview = workspace.Preview(kRoot);
    ASSERT_FALSE(preview.Issues.empty());
    const auto& issue = preview.Issues.front();
    EXPECT_EQ(issue.Reason, scene::ContentIssueReason::kInvalidValue);
    EXPECT_EQ(issue.Document, kRoot);
    EXPECT_EQ(issue.Placements, kMaterial.Object.Placements);
    EXPECT_EQ(issue.Node, kMaterial.Object.Node);
    EXPECT_EQ(issue.Component, kMaterial.Component);
    EXPECT_EQ(issue.Field, kMaterial.Field);
    EXPECT_EQ(issue.Path, "/overrides/0/original/json/asset");
    EXPECT_EQ(Bytes(ScenePath()), malformed);
    ASSERT_TRUE(EditMaterial(workspace, R"({"asset":"00000000000000000000000000009999"})"));
    EXPECT_TRUE(workspace.Preview(kRoot).Issues.empty());
}

TEST_F(AuthorDocument, UnpublishedScene)
{
    editor::EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(Refresh(index));
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    {
        editor::SceneDocumentSession session(host, index, WorkspaceRoot(), scene::BuiltinSceneSchema(),
                                             module::ModuleId{});
        EXPECT_EQ(session.OpenScene("/Game/Scenes/origin.scene", editor::DirtyChoice::kAsk).State,
                  editor::EditorOpenState::kOpened);
        if (auto* workspace = session.Workspace())
        {
            EXPECT_EQ(session.Root(), kRoot);
            EXPECT_EQ(session.Key(), kKey);
            const auto initial = workspace->Revision();
            session.Select(kMaterial.Object);
            EXPECT_EQ(workspace->Revision(), initial);
            EXPECT_TRUE(workspace->Preview(kRoot).Issues.empty());
            EXPECT_TRUE(EditMaterial(*workspace));
            EXPECT_TRUE(session.Save());
            EXPECT_FALSE(workspace->IsDirty(kRoot));
            EXPECT_NE(Bytes(ScenePath()), kOriginScene);
        }
        EXPECT_TRUE(session.Close());
    }
    EXPECT_TRUE(host.BeginShutdown(report));
    EXPECT_TRUE(host.TryFinishShutdown(report));
}
} // namespace
} // namespace pg::asset_tools::test
