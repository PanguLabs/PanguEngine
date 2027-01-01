#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetEdits.h>
#include <AssetFileTransaction.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <AuthorReferences.h>
#include <EditorAssetIndex.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::asset_tools::test
{
namespace
{
using Op = editor::AssetEditOperation;
using Decision = editor::AssetIdentityDecision;
constexpr std::string_view kPolicy = R"({
    "version":1,
    "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false},
              {"virtualPrefix":"/Engine","physicalRoot":"Engine","owner":"engine","readOnly":false}],
    "owners":[{"id":"game","domain":"Project"},{"id":"engine","domain":"Engine"}],
    "initialMappings":[],"cook":{"roots":[]}
})";
constexpr std::string_view kMeta =
    R"({"version":1,"asset":"00000000000000000000000000007000","importer":"BaseColorTexture","settings":{"maxSize":512}})";
constexpr AssetId kOld{.Low = 0x7000};
constexpr AssetId kTile{.Low = 0x5001};

class AssetEdit : public AssetWorkspace
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const auto& project = WorkspaceRoot();
        Assets = project / "Assets";
        ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(Assets));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Assets / "free.png", "free"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Assets / "free.png.meta", kMeta));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "raw.png", "new"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Engine/locked.png", "readonly"));
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(project / "Engine/locked.png.meta", ReplaceFixtureValue(kMeta, "7000", "7100")));
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000001'\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "AssetStage.json", kPolicy));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Out/keep.txt", "keep"));
        ASSERT_TRUE(Workspace.BindAssetEditHost(project, project / "Out"));
        ASSERT_NO_FATAL_FAILURE(Refresh());
        ASSERT_TRUE(Index.Disk().CanCheckDeletion()) << Index.Disk().Issues.front().Reason;
    }
    void Refresh()
    {
        const auto project =
            ReadAuthorProject(WorkspaceRoot() / "Project.toml", WorkspaceRoot() / "AssetStage.json", "Windows");
        ASSERT_TRUE(project) << project.error().Reason;
        ASSERT_TRUE(Index.RefreshAuthor(*project));
    }

    [[nodiscard]] auto Plan(const editor::AssetEdit& edit) const
    {
        return editor::PlanAssetEdit(Index, Workspace, edit);
    }
    void Exercise(const editor::AssetEdit& edit, std::size_t writes)
    {
        auto plan = Plan(edit);
        ASSERT_TRUE(plan);
        ASSERT_EQ(plan->WriteCount(), writes);
        AssetTree original;
        ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), original));
        const auto epoch = Index.Epoch();
        for (std::size_t i = 1; i <= writes; ++i)
        {
            SCOPED_TRACE(i);
            std::size_t reached{};
            ASSERT_FALSE(editor::detail::ApplyWithCheckpoint(Index, Workspace, *plan,
                                                             [&](std::size_t step)
                                                             {
                                                                 reached = step;
                                                                 return step != i;
                                                             }));
            ASSERT_EQ(reached, i);
            AssetTree restored;
            ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), restored));
            EXPECT_EQ(original, restored);
            EXPECT_EQ(Index.Epoch(), epoch);
        }
        ASSERT_TRUE(editor::ApplyAssetEdit(Index, Workspace, *plan));
        EXPECT_GT(Index.Epoch(), epoch);
        EXPECT_FALSE(editor::ApplyAssetEdit(Index, Workspace, *plan));
    }
    [[nodiscard]] const fs::path& Root() const { return Assets; }
    [[nodiscard]] editor::EditorAssetIndex& GetIndex() { return Index; }
    [[nodiscard]] editor::SceneWorkspace& GetWorkspace() { return Workspace; }

private:
    fs::path Assets;
    editor::EditorAssetIndex Index;
    editor::SceneWorkspace Workspace{scene::BuiltinSceneSchema()};
};

TEST_F(AssetEdit, GltfImageDependencies)
{
    constexpr std::string_view kImage = R"({"asset":{"version":"2.0"},"images":[{"uri":"../fr%65e.png"}]})";
    const auto mesh = Root() / "Meshes/wall.gltf";
    const editor::AssetEdit move{
        .Operation = Op::kMove,
        .Source = "/Game/free.png",
        .Target = "/Game/renamed.png",
        .Expected = kOld,
    };
    const editor::AssetEdit remove{
        .Operation = Op::kDelete,
        .Source = "/Game/free.png",
        .Target = {},
        .Expected = kOld,
    };
    const auto stale = Plan(move);
    ASSERT_TRUE(stale);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(mesh, kImage));
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *stale));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_TRUE(GetIndex().Disk().CanCheckDeletion()) << GetIndex().Disk().Issues.front().Reason;
    // 作者路径保护不改变实际网格转换的缓冲输入集合。
    EXPECT_TRUE(GetIndex().Disk().Snapshot->FindFileUsers("/Game/free.png").empty());
    EXPECT_FALSE(Plan(move));
    EXPECT_FALSE(Plan(remove));
    EXPECT_FALSE(Plan({.Operation = Op::kMoveOut,
                       .Source = "/Game/free.png",
                       .Target = {},
                       .External = WorkspaceRoot() / "Out/free.png",
                       .Expected = kOld}));
    const auto uses = editor::FindAuthorUses(GetIndex(), GetWorkspace(), kOld);
    ASSERT_TRUE(uses);
    EXPECT_TRUE(std::ranges::any_of(*uses,
                                    [](const auto& use)
                                    {
                                        return use.Reason == editor::AuthorUseReason::kAuxiliaryInput &&
                                               use.Key == "/Game/meshes/wall.gltf" && use.Location == "/images/0/uri";
                                    }));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(mesh, ReplaceFixtureValue(kImage, "../fr%65e.png", "../missing.png")));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_FALSE(Plan(move));
    EXPECT_FALSE(Plan(remove));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(mesh, ReplaceFixtureValue(kImage, "../fr%65e.png", "../Textures/tile.png")));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_TRUE(Plan(move));
    EXPECT_TRUE(Plan(remove));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        mesh,
        R"({"asset":{"version":"2.0"},"buffers":[{"uri":"wall-data.bin","byteLength":4}],"bufferViews":[{"buffer":0,"byteLength":4}],"images":[{"bufferView":0,"mimeType":"image/png"},{"uri":"data:image/png;base64,QUJDRA=="}]})"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_TRUE(Plan(move));
    EXPECT_TRUE(Plan(remove));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(mesh, R"({"asset":{"version":"2.0"},"extensions":{"vendor":{"uri":"free.png"}}})"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_FALSE(Plan(move));
    EXPECT_FALSE(Plan(remove));
}

TEST_F(AssetEdit, ReleasedOriginalKey)
{
    const auto putBack = [&](AssetId previous)
    {
        EXPECT_FALSE(GetIndex().PreviousIdentity("/Game/free.png").IsValid());
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "free.png", "replacement"));
        ASSERT_NO_FATAL_FAILURE(Refresh());
        EXPECT_TRUE(Plan({.Operation = Op::kImport,
                          .Decision = Decision::kPair,
                          .Source = "/Game/free.png",
                          .Target = {},
                          .Expected = {.Low = 0x7777}}));
        const auto create =
            Plan({.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/free.png", .Target = {}});
        ASSERT_TRUE(create);
        EXPECT_NE(create->Id(), previous);
        ASSERT_TRUE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *create));
    };
    const auto move =
        Plan({.Operation = Op::kMove, .Source = "/Game/free.png", .Target = "/Game/moved.png", .Expected = kOld});
    ASSERT_TRUE(move);
    ASSERT_TRUE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *move));
    ASSERT_NO_FATAL_FAILURE(putBack(kOld));
    const auto second = GetIndex().PreviousIdentity("/Game/free.png");
    const auto out = Plan({
        .Operation = Op::kMoveOut,
        .Source = "/Game/free.png",
        .Target = {},
        .External = WorkspaceRoot() / "Out/free.png",
        .Expected = second,
    });
    ASSERT_TRUE(out);
    ASSERT_TRUE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *out));
    ASSERT_NO_FATAL_FAILURE(putBack(second));
    const auto third = GetIndex().PreviousIdentity("/Game/free.png");
    const auto remove = Plan({.Operation = Op::kDelete, .Source = "/Game/free.png", .Target = {}, .Expected = third});
    ASSERT_TRUE(remove);
    ASSERT_TRUE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *remove));
    ASSERT_NO_FATAL_FAILURE(putBack(third));
    std::error_code error;
    ASSERT_TRUE(fs::remove(Root() / "moved.png.meta", error));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_EQ(GetIndex().PreviousIdentity("/Game/moved.png"), kOld);
    EXPECT_FALSE(
        Plan({.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/moved.png", .Target = {}}));
}

TEST_F(AssetEdit, PhysicalMoveOutBoundary)
{
    const auto engine = WorkspaceRoot() / "Engine";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(engine / "Nested/keep.txt", "untouched"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    AssetTree before;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(engine, before));
    const auto reject = [&](const fs::path& root)
    {
        SCOPED_TRACE(root);
        if (GetWorkspace().BindAssetEditHost(WorkspaceRoot(), root))
        {
            EXPECT_FALSE(Plan({.Operation = Op::kMoveOut,
                               .Source = "/Game/free.png",
                               .Target = {},
                               .External = root / "moved.png",
                               .Expected = kOld}));
        }
    };
    reject(engine);
    reject(engine / "Nested");
    reject(WorkspaceRoot());
    // 大小写不敏感卷可能用不同拼写打开同一个目录或它的子目录。
    const auto alternate = WorkspaceRoot() / "engine";
    std::error_code error;
    const bool insensitive = fs::exists(alternate, error);
    RecordProperty("caseInsensitiveVolume", insensitive ? "true" : "false");
    if (insensitive)
    {
        ASSERT_TRUE(fs::equivalent(engine, alternate, error));
        reject(alternate);
        reject(alternate / "Nested");
    }
    ASSERT_FALSE(error);
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(engine, after));
    EXPECT_EQ(before, after);
}

TEST_F(AssetEdit, IdentityAndRollback)
{
    ASSERT_NO_FATAL_FAILURE(Exercise(
        {.Operation = Op::kMove, .Source = "/Game/free.png", .Target = "/Game/moved.png", .Expected = kOld}, 2));
    const auto* moved = GetIndex().FindEntry("/Game/moved.png");
    ASSERT_NE(moved, nullptr);
    EXPECT_EQ(moved->Id, kOld);
    ASSERT_NO_FATAL_FAILURE(Exercise(
        {.Operation = Op::kCopy, .Source = "/Game/moved.png", .Target = "/Game/copy.png", .Expected = kOld}, 2));
    const auto* copy = GetIndex().FindEntry("/Game/copy.png");
    ASSERT_NE(copy, nullptr);
    EXPECT_NE(copy->Id, kOld);
    ASSERT_TRUE(copy->EffectiveSettings.MaxSize);
    EXPECT_EQ(copy->EffectiveSettings.MaxSize.value_or(TextureSizeSetting{}).Value, 512U);
    ASSERT_NO_FATAL_FAILURE(
        Exercise({.Operation = Op::kDelete, .Source = "/Game/copy.png", .Target = {}, .Expected = copy->Id}, 2));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kImport,
                                      .Decision = Decision::kNew,
                                      .Source = {},
                                      .Target = "/Game/new.png",
                                      .External = WorkspaceRoot() / "raw.png"},
                                     2));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kMoveOut,
                                      .Source = "/Game/moved.png",
                                      .Target = {},
                                      .External = WorkspaceRoot() / "Out/moved.png",
                                      .Expected = kOld},
                                     2));
    AssetTree tree;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot() / "Out", tree));
    EXPECT_EQ(tree.at("moved.png"), "free");
    EXPECT_EQ(tree.at("moved.png.meta"), kMeta);
}

TEST_F(AssetEdit, SwappedParent)
{
    const auto outside = WorkspaceRoot() / "Out";
    const auto dir = Root() / "Textures";
    const editor::AssetEdit edit{
        .Operation = Op::kImport,
        .Decision = Decision::kNew,
        .Source = {},
        .Target = "/Game/textures/new.png",
        .External = WorkspaceRoot() / "raw.png",
    };
    auto plan = Plan(edit);
    ASSERT_TRUE(plan);
    AssetTree before;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(outside, before));
    std::error_code error;
    fs::rename(dir, Root() / "Old", error);
    ASSERT_FALSE(error);
    fs::create_directory_symlink(outside, dir, error);
    if (error)
    {
        ASSERT_TRUE(fs::create_directory(dir, error));
    }
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *plan));
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(outside, after));
    EXPECT_EQ(after, before);
    ASSERT_TRUE(fs::remove(dir, error));
    fs::rename(Root() / "Old", dir, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(dir / "new.png.meta", "claimed"));
    const auto claimed = editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *plan);
    ASSERT_FALSE(claimed);
    EXPECT_EQ(claimed.error(), editor::MakeAssetEditError(editor::AssetEditFailure::kTargetOccupied));
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(dir, after));
    EXPECT_EQ(after.at("new.png.meta"), "claimed");
    EXPECT_FALSE(after.contains("new.png"));
}
TEST_F(AssetEdit, ColdRescan)
{
    const auto meta = Root() / "Textures/tile.png.meta";
    const auto backup = WorkspaceRoot() / "tile.png.meta";
    std::error_code error;
    fs::rename(meta, backup, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Refresh());
    const auto has = [&](AssetIssueCategory category)
    {
        return std::ranges::find(GetIndex().Disk().Issues, category, &AssetIssue::Category) !=
               GetIndex().Disk().Issues.end();
    };
    ASSERT_TRUE(has(AssetIssueCategory::kMissingSidecar));
    EXPECT_FALSE(Plan(
        {.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/textures/tile.png", .Target = {}}));
    EXPECT_FALSE(Plan({.Operation = Op::kDelete, .Source = "/Game/free.png", .Target = {}, .Expected = kOld}));
    editor::AssetEdit restore{
        .Operation = Op::kImport,
        .Decision = Decision::kRestore,
        .Source = "/Game/textures/tile.png",
        .Target = {},
        .External = backup,
        .Expected = kTile,
    };
    ASSERT_NO_FATAL_FAILURE(Exercise(restore, 1));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(meta, "{broken"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_FALSE(GetIndex().Disk().CanCheckDeletion());
    ASSERT_NO_FATAL_FAILURE(Exercise(restore, 2));
    fs::rename(meta, Root() / "lost.png.meta", error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_TRUE(has(AssetIssueCategory::kOrphanSidecar));
    restore.External = Root() / "lost.png.meta";
    ASSERT_NO_FATAL_FAILURE(Exercise(restore, 1));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "duplicate.png", "copy"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "duplicate.png.meta", kOriginTileMeta));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_TRUE(has(AssetIssueCategory::kDuplicateIdentity));
    ASSERT_EQ(GetIndex().Disk().Snapshot->FindSource(kTile).size(), 2U);
    EXPECT_FALSE(Plan(
        {.Operation = Op::kCopy, .Source = "/Game/duplicate.png", .Target = "/Game/other.png", .Expected = kTile}));
    ASSERT_NO_FATAL_FAILURE(
        Exercise({.Operation = Op::kRepairCopy, .Source = "/Game/duplicate.png", .Target = {}, .Expected = kTile}, 2));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_EQ(GetIndex().Disk().Snapshot->FindSource(kTile).size(), 1U);
    EXPECT_EQ(GetIndex().Disk().Snapshot->FindSource(kTile).front()->Analysis.Key, "/Game/textures/tile.png");
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        Root() / "Texture.importpreset",
        R"({"version":1,"asset":"00000000000000000000000000007001","importer":"BaseColorTexture","settings":{"maxSize":512}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        Root() / "free.png.meta",
        ReplaceFixtureValue(kMeta, R"("settings")", R"("preset":"00000000000000000000000000007001","settings")")));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_TRUE(GetIndex().Disk().CanCheckDeletion());
    EXPECT_FALSE(Plan(
        {.Operation = Op::kDelete, .Source = "/Game/texture.importpreset", .Target = {}, .Expected = {.Low = 0x7001}}));
    EXPECT_FALSE(Plan(
        {.Operation = Op::kDelete, .Source = "/Game/input/gameplay.input", .Target = {}, .Expected = {.Low = 0x3000}}));
    EXPECT_FALSE(
        Plan({.Operation = Op::kDelete, .Source = "/Game/textures/tile.png", .Target = {}, .Expected = kTile}));
}

TEST_F(AssetEdit, ImportBoundaries)
{
    AssetTree before;
    const auto engine = WorkspaceRoot() / "Engine";
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(engine, before));
    EXPECT_FALSE(
        Plan({.Operation = Op::kDelete, .Source = "/Engine/locked.png", .Target = {}, .Expected = {.Low = 0x7100}}));
    EXPECT_FALSE(
        Plan({.Operation = Op::kMove, .Source = "/Game/free.png", .Target = "/Engine/free.png", .Expected = kOld}));
    EXPECT_FALSE(Plan(
        {.Operation = Op::kMove, .Source = "/Game/free.png", .Target = "/Game/../Engine/free.png", .Expected = kOld}));
    EXPECT_FALSE(
        Plan({.Operation = Op::kCopy, .Source = "/Game/free.png", .Target = "/Game/FREE.png", .Expected = kOld}));
    EXPECT_FALSE(Plan(
        {.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/meshes/wall-data.bin", .Target = {}}));
    EXPECT_FALSE(
        Plan({.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/scene.schema", .Target = {}}));
    EXPECT_FALSE(Plan({.Operation = Op::kMove,
                       .Source = "/Game/meshes/wall.gltf",
                       .Target = "/Game/wall.gltf",
                       .Expected = {.Low = 0x4000}}));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kMove,
                                      .Source = "/Game/meshes/wall.gltf",
                                      .Target = "/Game/meshes/new.gltf",
                                      .Expected = {.Low = 0x4000}},
                                     2));
    const auto external = WorkspaceRoot() / "new.gltf";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(external, R"({"asset":{"version":"2.0"}})"));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kImport,
                                      .Decision = Decision::kNew,
                                      .Source = {},
                                      .Target = "/Game/import.gltf",
                                      .External = external},
                                     2));
    ASSERT_NE(GetIndex().FindEntry("/Game/import.gltf"), nullptr);
    EXPECT_EQ(GetIndex().FindEntry("/Game/import.gltf")->Kind, AssetKind::kMesh);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "unknown.png", "input"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_FALSE(Plan({.Operation = Op::kImport, .Source = "/Game/unknown.png", .Target = {}}));
    EXPECT_FALSE(Plan({.Operation = Op::kImport,
                       .Decision = Decision::kPair,
                       .Source = "/Game/unknown.png",
                       .Target = {},
                       .Expected = {.Low = 0x7100}}));
    EXPECT_FALSE(Plan({.Operation = Op::kImport,
                       .Decision = Decision::kPair,
                       .Source = "/Game/unknown.png",
                       .Target = {},
                       .Expected = {.Low = 0x6000}}));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kImport,
                                      .Decision = Decision::kPair,
                                      .Source = "/Game/unknown.png",
                                      .Target = {},
                                      .Expected = {.Low = 0x7200}},
                                     1));
    const editor::SceneWorkspace unbound(scene::BuiltinSceneSchema());
    EXPECT_FALSE(editor::PlanAssetEdit(
        GetIndex(), unbound, {.Operation = Op::kDelete, .Source = "/Game/free.png", .Target = {}, .Expected = kOld}));
    ASSERT_TRUE(GetWorkspace().BindAssetEditHost(WorkspaceRoot()));
    EXPECT_FALSE(Plan({.Operation = Op::kMoveOut,
                       .Source = "/Game/free.png",
                       .Target = {},
                       .External = WorkspaceRoot() / "Out/free.png",
                       .Expected = kOld}));
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(engine, after));
    EXPECT_EQ(before, after);
}

TEST_F(AssetEdit, CompetingAuthor)
{
    const auto move =
        Plan({.Operation = Op::kMove, .Source = "/Game/free.png", .Target = "/Game/moved.png", .Expected = kOld});
    ASSERT_TRUE(move);
    bool reached{};
    EXPECT_FALSE(editor::detail::ApplyWithCheckpoint(GetIndex(), GetWorkspace(), *move,
                                                     [&](std::size_t step)
                                                     {
                                                         if (step == 1)
                                                         {
                                                             reached = true;
                                                             WriteAssetFixture(Root() / "moved.png.meta", "theirs");
                                                         }
                                                         return true;
                                                     }));
    ASSERT_TRUE(reached);
    AssetTree tree;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(Root(), tree));
    EXPECT_EQ(tree.at("moved.png.meta"), "theirs");
    EXPECT_EQ(tree.at("free.png"), "free");
    EXPECT_EQ(tree.at("free.png.meta"), kMeta);
    EXPECT_FALSE(tree.contains("moved.png"));
    std::error_code error;
    ASSERT_TRUE(fs::remove(Root() / "moved.png.meta", error));
    const auto deletion = Plan({.Operation = Op::kDelete, .Source = "/Game/free.png", .Target = {}, .Expected = kOld});
    ASSERT_TRUE(deletion);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        Root() / "new.material",
        R"({"version":1,"asset":"00000000000000000000000000008000","baseColorTexture":"00000000000000000000000000007000"})"));
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *deletion));
    ASSERT_TRUE(fs::remove(Root() / "new.material", error));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "free.png", "same"));
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *deletion));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "free.png", "free"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        WorkspaceRoot() / "AssetStage.json",
        ReplaceFixtureValue(kPolicy, R"("roots":[])", R"("roots":["00000000000000000000000000007000"])")));
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *deletion));
}

TEST_F(AssetEdit, KnownMoveAndRefreshFailure)
{
    std::error_code error;
    fs::rename(Root() / "free.png", Root() / "detached.png", error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_FALSE(
        Plan({.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/detached.png", .Target = {}}));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kImport,
                                      .Decision = Decision::kRestore,
                                      .Source = "/Game/detached.png",
                                      .Target = {},
                                      .External = Root() / "free.png.meta",
                                      .Expected = kOld},
                                     1));
    const auto plan =
        Plan({.Operation = Op::kCopy, .Source = "/Game/detached.png", .Target = "/Game/copied.png", .Expected = kOld});
    ASSERT_TRUE(plan);
    const auto before = GetIndex().Epoch();
    EXPECT_FALSE(editor::detail::ApplyWithCheckpoint(GetIndex(), GetWorkspace(), *plan,
                                                     [&](std::size_t step)
                                                     {
                                                         if (step == plan->WriteCount())
                                                         {
                                                             WriteAssetFixture(Root() / "unknown.png",
                                                                               "another author");
                                                         }
                                                         return true;
                                                     }));
    EXPECT_EQ(GetIndex().Epoch(), before);
    AssetTree tree;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(Root(), tree));
    EXPECT_EQ(tree.at("unknown.png"), "another author");
    EXPECT_FALSE(tree.contains("copied.png"));
    EXPECT_FALSE(tree.contains("copied.png.meta"));
}

TEST_F(AssetEdit, ReoccupiedOriginal)
{
    const auto deletion = Plan({.Operation = Op::kDelete, .Source = "/Game/free.png", .Target = {}, .Expected = kOld});
    ASSERT_TRUE(deletion);
    EXPECT_FALSE(editor::detail::ApplyWithCheckpoint(GetIndex(), GetWorkspace(), *deletion,
                                                     [&](std::size_t step)
                                                     {
                                                         EXPECT_EQ(step, 1U);
                                                         WriteAssetFixture(Root() / "free.png", "replacement");
                                                         return false;
                                                     }));
    ASSERT_TRUE(GetIndex().Disk().Stale);
    ASSERT_EQ(GetIndex().RecoveryFiles().size(), 1U);
    const auto backup = GetIndex().RecoveryFiles().front();
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(Root(), after));
    EXPECT_EQ(after.at("free.png"), "replacement");
    EXPECT_EQ(after.at(backup.filename()), "free");
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_EQ(GetIndex().RecoveryFiles().size(), 1U);
    EXPECT_EQ(GetIndex().RecoveryFiles().front(), backup);
}

TEST_F(AssetEdit, NativeDocuments)
{
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kCreateMaterial,
                                      .Source = "/Game/free.png",
                                      .Target = "/Game/new.material",
                                      .Expected = kOld},
                                     1));
    ASSERT_NO_FATAL_FAILURE(Exercise({.Operation = Op::kCopy,
                                      .Source = "/Game/materials/tile.material",
                                      .Target = "/Game/two.material",
                                      .Expected = {.Low = 0x6001}},
                                     1));
    const auto* copy = GetIndex().Disk().Snapshot->FindSourceAt("/Game/two.material");
    ASSERT_NE(copy, nullptr);
    ASSERT_EQ(copy->Analysis.References.size(), 1U);
    EXPECT_EQ(copy->Analysis.References.front().Target.Asset, kTile);
    constexpr AssetId kRoot{.Low = 0x1000};
    const auto scene = Root() / "Scenes/origin.scene";
    ASSERT_TRUE(GetWorkspace().Register(kRoot, scene, scene::DocumentKind::kScene));
    ASSERT_TRUE(GetWorkspace().Open(kRoot, scene));
    constexpr AssetId kPanel{.Low = 0x2000};
    ASSERT_TRUE(GetWorkspace().Register(kPanel, Root() / "Prefabs/panel.prefab", scene::DocumentKind::kPrefab));
    const editor::AssetEdit relocate{
        .Operation = Op::kMove,
        .Source = "/Game/scenes/origin.scene",
        .Target = "/Game/other.scene",
        .Expected = kRoot,
    };
    auto stale = Plan(relocate);
    ASSERT_TRUE(stale);
    ASSERT_TRUE(stale->ConfirmPaths(stale->PathUses()));
    const scene::FieldKey material{
        .Object = {.Placements = {{.Low = 0x1020}}, .Node = {.Low = 0x2001}},
        .Component = scene::kSceneRenderableComponent,
        .Field = scene::kSceneMaterialField,
    };
    ASSERT_TRUE(GetWorkspace().Apply(
        {.Document = kRoot,
         .Operations = {{.Document = kRoot, .Change = editor::RestoreInheritance{.Key = material}}}}));
    EXPECT_FALSE(Plan(relocate));
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *stale));
    ASSERT_TRUE(GetWorkspace().Save(kRoot));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    auto plan = Plan(relocate);
    ASSERT_TRUE(plan);
    EXPECT_FALSE(plan->ConfirmPaths({}));
    EXPECT_FALSE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *plan));
    EXPECT_TRUE(plan->ConfirmPaths(plan->PathUses()));
    ASSERT_TRUE(editor::ApplyAssetEdit(GetIndex(), GetWorkspace(), *plan));
    EXPECT_TRUE(GetWorkspace().Open(kRoot, Root() / "other.scene"));
    ASSERT_TRUE(GetWorkspace().Undo());
    EXPECT_TRUE(GetWorkspace().IsDirty(kRoot));
    EXPECT_TRUE(GetWorkspace().Save(kRoot));
}
} // namespace
} // namespace pg::asset_tools::test
