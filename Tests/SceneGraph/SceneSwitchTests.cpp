#include "../ECS/EcsHostFixture.h"
#include "EditorProjectFixture.h"
#include <AuthorScene.h>
#include <ModuleIdentity.h>

#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleError.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <World.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace scene;
namespace fs = std::filesystem;

constexpr AssetId kSceneA{.Low = 1};
constexpr AssetId kSceneB{.Low = 2};
constexpr AssetId kDuplicate{.Low = 3};
constexpr NodeId kDoor{.Low = 1};
constexpr std::string_view kFirst = "/Game/scenes/a.scene";
constexpr std::string_view kSecond = "/Game/other/b.scene";
constexpr std::string_view kBroken = "/Game/scenes/broken.scene";
constexpr std::string_view kMissing = "/Game/scenes/missing.scene";
constexpr std::string_view kConflict = "/Game/other/duplicate.scene";
constexpr std::string_view kTexture = "/Game/textures/door.png";
constexpr std::string_view kInitialPosition = "[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]";
constexpr std::string_view kEditedPosition = "[1,0,0,0,0,1,0,0,0,0,1,0,5,0,0,1]";
const ObjectKey kDoorPath{.Placements = {}, .Node = kDoor};
const FieldKey kTransform{.Object = kDoorPath, .Component = kSceneSpatialComponent, .Field = kSceneLocalTransformField};

// NOLINTBEGIN(bugprone-unchecked-optional-access) 测试先用致命断言检查结果。
class SceneSwitch : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, Report));
        // CTest 保留历次运行的产物，夹具每次使用新的项目目录。
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto project = fs::path{"SceneSwitch-" + std::to_string(stamp)} / "Project";
        std::error_code error;
        ASSERT_TRUE(fs::create_directories(project, error)) << error.message();
        ProjectRoot = fs::canonical(project, error);
        ASSERT_FALSE(error) << error.message();
        ASSERT_NO_FATAL_FAILURE(WriteScene(kFirst, kSceneA));
        ASSERT_NO_FATAL_FAILURE(WriteScene(kSecond, kSceneB, true));
        ASSERT_NO_FATAL_FAILURE(WriteScene(kConflict, kDuplicate));
        ASSERT_NO_FATAL_FAILURE(WriteScene("/Game/scenes/duplicate.scene", kDuplicate));
        ASSERT_NO_FATAL_FAILURE(Write(kBroken, "{"));
        ASSERT_NO_FATAL_FAILURE(Write(kTexture, "source texture"));
        Session.emplace(Host, Index, ProjectRoot, BuiltinSceneSchema(), module::ModuleId{});
        ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(Index, ProjectRoot));
    }

    void TearDown() override
    {
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
        }
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }

    void Write(std::string_view key, std::string_view text) const
    {
        const auto path = AuthoredAssets() / key.substr(6);
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        ASSERT_FALSE(error);
        std::ofstream output(path, std::ios::binary);
        output << text;
        output.close();
        ASSERT_TRUE(output);
    }

    void WriteScene(std::string_view key, AssetId id, bool renderable = false,
                    std::vector<DocumentPlacement> placements = {}) const
    {
        DocumentNode door{
            .Id = kDoor,
            .Name = "Door",
            .Parent = {},
            .Components =
                {
                    {
                        .Id = kSceneSpatialComponent,
                        .Fields =
                            {
                                {
                                    .Id = kSceneLocalTransformField,
                                    .Value = {.Type = kSceneAffineType, .Data = std::string(kInitialPosition)},
                                },
                            },
                    },
                },
        };
        if (renderable)
        {
            door.Components.push_back({
                .Id = kSceneRenderableComponent,
                .Fields =
                    {
                        {
                            .Id = kSceneMeshField,
                            .Value =
                                {
                                    .Type = kSceneResourceKeyType,
                                    .Data = R"({"asset":"00000000000000000000000000004000"})",
                                },
                        },
                        {
                            .Id = kSceneMaterialField,
                            .Value =
                                {
                                    .Type = kSceneResourceKeyType,
                                    .Data = R"({"asset":"00000000000000000000000000006001"})",
                                },
                        },
                    },
            });
        }
        const auto bytes = EncodeDocument({
            .Asset = id,
            .Kind = DocumentKind::kScene,
            .Nodes = {door},
            .Placements = std::move(placements),
            .Overrides = {},
        });
        ASSERT_TRUE(bytes);
        ASSERT_NO_FATAL_FAILURE(Write(key, *bytes));
    }

    void MoveDoor(AssetId id)
    {
        ASSERT_TRUE(Session->Workspace()->Apply({
            .Document = id,
            .Operations = {{.Document = id,
                            .Change =
                                SetField{.Key = kTransform,
                                         .Value = {.Type = kSceneAffineType, .Data = std::string(kEditedPosition)}}}},
        }));
    }

    SceneDocumentSession& Documents() noexcept { return *Session; }
    engine::HostOperationReport& HostReport() noexcept { return Report; }
    EditorAssetIndex& Assets() noexcept { return Index; }
    [[nodiscard]] const fs::path& ConfirmedProject() const noexcept { return ProjectRoot; }
    [[nodiscard]] fs::path AuthoredAssets() const { return ProjectRoot / "Assets"; }

private:
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    EditorAssetIndex Index;
    fs::path ProjectRoot;
    std::optional<SceneDocumentSession> Session;
};

TEST_F(SceneSwitch, RequiresMountedAuthorKey)
{
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    for (const auto* key : {
             "scenes/a.scene",
             "/Game/scenes/../other/b.scene",
             "/Game//other/b.scene",
             "/Game/other\\b.scene",
             "/Unknown/other/b.scene",
         })
    {
        SCOPED_TRACE(key);
        const auto result = Documents().OpenScene(key, DirtyChoice::kAsk);
        EXPECT_EQ(result.State, EditorOpenState::kRetained);
        ASSERT_TRUE(result.AssetFailure);
        EXPECT_EQ(result.AssetFailure->Reason, AssetIssueReason::kInvalidPath);
        EXPECT_EQ(Documents().Root(), kSceneA);
    }
}

TEST_F(SceneSwitch, DiscardIntoBrokenScene)
{
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    ASSERT_NO_FATAL_FAILURE(MoveDoor(kSceneA));
    Documents().Select(kDoorPath);
    for (const auto target : {kConflict, kBroken, kMissing})
    {
        EXPECT_EQ(Documents().OpenScene(target, DirtyChoice::kAsk).State, EditorOpenState::kNeedsDecision);
        const auto result = Documents().OpenScene(target, DirtyChoice::kDiscard);
        EXPECT_EQ(result.State, EditorOpenState::kRetained);
        EXPECT_TRUE(result.AssetFailure);
        EXPECT_EQ(Documents().Root(), kSceneA);
        EXPECT_EQ(Documents().Selection(), kDoorPath);
        EXPECT_TRUE(Documents().Workspace()->IsDirty(kSceneA));
        const auto document = Documents().Workspace()->Read(kSceneA);
        ASSERT_TRUE(document);
        EXPECT_EQ(std::get<std::string>(document->Nodes.front().Components.front().Fields.front().Value.Data),
                  kEditedPosition);
    }
    // 刷新后文件也可能被外部写坏或替换。
    ASSERT_NO_FATAL_FAILURE(Write(kSecond, "{"));
    const auto stale = Documents().OpenScene(kSecond, DirtyChoice::kDiscard);
    ASSERT_EQ(stale.State, EditorOpenState::kRetained);
    ASSERT_TRUE(stale.EditFailure);
    EXPECT_EQ(Documents().Selection(), kDoorPath);
    EXPECT_TRUE(Documents().Workspace()->IsDirty(kSceneA));
    ASSERT_TRUE(Documents().Workspace()->Undo());
    EXPECT_FALSE(Documents().Workspace()->IsDirty(kSceneA));
}

TEST_F(SceneSwitch, CancelSaveFailureAndBusyRetirement)
{
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    ASSERT_NO_FATAL_FAILURE(MoveDoor(kSceneA));
    Documents().Select(kDoorPath);
    auto old = Documents().Play()->PreviewWorld().TryBorrow();
    ASSERT_TRUE(old);
    EXPECT_EQ(Documents().OpenScene("/Game/Scenes/a.scene", DirtyChoice::kAsk).State, EditorOpenState::kFocused);
    EXPECT_EQ(Documents().OpenScene(kSecond, DirtyChoice::kCancel).State, EditorOpenState::kRetained);
    ASSERT_TRUE(Documents().Play()->RequestPlay());
    EXPECT_EQ(Documents().OpenScene(kSecond, DirtyChoice::kDiscard).State, EditorOpenState::kStopPlay);
    ASSERT_TRUE(Documents().Play()->StopPlay(HostReport()));

    std::error_code error;
    const auto original = AuthoredAssets() / kFirst.substr(6);
    auto backup = original;
    backup += ".backup";
    fs::rename(original, backup, error);
    ASSERT_FALSE(error);
    fs::create_directory(original, error);
    ASSERT_FALSE(error);
    const auto failed = Documents().OpenScene(kSecond, DirtyChoice::kSave);
    EXPECT_EQ(failed.State, EditorOpenState::kRetained);
    ASSERT_TRUE(failed.EditFailure);
    EXPECT_EQ(failed.EditFailure->Reason, EditErrorReason::kVersionChanged);
    EXPECT_TRUE(Documents().Workspace()->IsDirty(kSceneA));
    EXPECT_EQ(Documents().Selection(), kDoorPath);
    const auto document = Documents().Workspace()->Read(kSceneA);
    ASSERT_TRUE(document);
    EXPECT_EQ(std::get<std::string>(document->Nodes.front().Components.front().Fields.front().Value.Data),
              kEditedPosition);

    ASSERT_TRUE(fs::remove(original, error));
    ASSERT_FALSE(error);
    fs::rename(backup, original, error);
    ASSERT_FALSE(error);
    constexpr PlacementId kPlaced{.Low = 10};
    ASSERT_NO_FATAL_FAILURE(WriteScene(
        kSecond, kSceneB, false, {{.Id = kPlaced, .Asset = kSceneA, .Kind = PlacementKind::kScene, .Parent = {}}}));
    ASSERT_TRUE(Assets().RefreshAuthor(*Assets().Author()));
    ASSERT_EQ(Documents().OpenScene(kSecond, DirtyChoice::kSave).State, EditorOpenState::kOpened);
    EXPECT_EQ(Documents().Root(), kSceneB);
    EXPECT_FALSE(Documents().Selection());
    const auto nested = Documents().Play()->FindPreview({.Instance = {kPlaced}, .Object = kDoorPath});
    ASSERT_TRUE(nested);
    {
        const auto world = Documents().Play()->PreviewWorld().TryBorrow();
        ASSERT_TRUE(world);
        const auto transform = (*world)->Scenes().WorldTransform(*nested);
        ASSERT_TRUE(transform);
        constexpr auto kTranslationX = 12;
        EXPECT_DOUBLE_EQ(transform->Elements.at(kTranslationX), 5.0);
    }
    const auto busy = Documents().RetirePrevious();
    ASSERT_FALSE(busy);
    EXPECT_EQ(busy.error(), module::MakeModuleError(module::ModuleError::kBusy));
    EXPECT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kRetiring);
    old->Release();
    ASSERT_TRUE(Documents().RetirePrevious());
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    const auto saved = Documents().Workspace()->Read(kSceneA);
    ASSERT_TRUE(saved);
    EXPECT_EQ(std::get<std::string>(saved->Nodes.front().Components.front().Fields.front().Value.Data),
              kEditedPosition);
}

TEST_F(SceneSwitch, RefreshedConflictBlocksFocusingCurrentScene)
{
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    ASSERT_NO_FATAL_FAILURE(MoveDoor(kSceneA));
    Documents().Select(kDoorPath);
    const auto preview = Documents().Play()->PreviewReport().World;
    constexpr std::string_view kCopy = "/Game/scenes/copy.scene";
    ASSERT_NO_FATAL_FAILURE(WriteScene(kCopy, kSceneA));
    ASSERT_TRUE(Assets().RefreshAuthor(*Assets().Author()));

    const auto result = Documents().OpenScene("/Game/Scenes/a.scene", DirtyChoice::kAsk);
    EXPECT_EQ(result.State, EditorOpenState::kRetained);
    ASSERT_TRUE(result.AssetFailure);
    EXPECT_EQ(result.AssetFailure->Reason, AssetIssueReason::kDuplicateIdentity);
    EXPECT_EQ(result.AssetFailure->Id, kSceneA);
    EXPECT_EQ(result.AssetFailure->Paths, (std::vector<std::string>{std::string{kFirst}, std::string{kCopy}}));
    EXPECT_EQ(Documents().Play()->PreviewReport().World, preview);
    EXPECT_EQ(Documents().Selection(), kDoorPath);
    EXPECT_TRUE(Documents().Workspace()->IsDirty(kSceneA));
    EXPECT_TRUE(Documents().Workspace()->Undo());
}

TEST_F(SceneSwitch, OpenUnlistedWithMissingTexture)
{
    ASSERT_TRUE(Assets().RefreshAuthor(*Assets().Author()));
    ASSERT_EQ(Documents().OpenScene(kSecond, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    ASSERT_TRUE(Documents().Play()->PreviewReport().Issues.empty());
    const auto door = Documents().Play()->FindPreview({.Instance = {}, .Object = kDoorPath});
    auto world = Documents().Play()->PreviewWorld().TryBorrow();
    ASSERT_TRUE(door);
    ASSERT_TRUE(world);
    const auto entity = (*world)->Scenes().Resolve(*door);
    ASSERT_TRUE(entity);
    (*world)->Native().component<SceneRenderable>();
    const auto* renderable = entity->try_get<SceneRenderable>();
    ASSERT_NE(renderable, nullptr);
    ASSERT_TRUE(renderable->Material.Product);
    EXPECT_EQ(AuthorProduct(*renderable->Material.Product).Asset.Low, 0x6001U);
    world->Release();
    ASSERT_NO_FATAL_FAILURE(MoveDoor(kSceneB));
    ASSERT_TRUE(Documents().Save());
    EXPECT_FALSE(Documents().Workspace()->IsDirty(kSceneB));
    ASSERT_TRUE(Documents().Close());
    ASSERT_TRUE(Assets().RefreshAuthor(*Assets().Author()));
    ASSERT_EQ(Documents().OpenScene(kSecond, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    const auto saved = Documents().Workspace()->Read(kSceneB);
    ASSERT_TRUE(saved);
    EXPECT_EQ(std::get<std::string>(saved->Nodes.front().Components.front().Fields.front().Value.Data),
              kEditedPosition);
}
TEST_F(SceneSwitch, KeepsPartialPreviewForMissingDependency)
{
    constexpr AssetId kMissingPrefab{.Low = 20};
    ASSERT_NO_FATAL_FAILURE(
        WriteScene(kSecond, kSceneB, false,
                   {{.Id = {.Low = 1}, .Asset = kMissingPrefab, .Kind = PlacementKind::kPrefab, .Parent = {}}}));
    ASSERT_TRUE(Assets().RefreshAuthor(*Assets().Author()));
    ASSERT_EQ(Documents().OpenScene(kSecond, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    const auto& issues = Documents().Play()->PreviewReport().Issues;
    ASSERT_FALSE(issues.empty());
    EXPECT_EQ(issues.front().Reason, ContentIssueReason::kMissingAsset);
    EXPECT_TRUE(Documents().Play()->FindPreview({.Instance = {}, .Object = kDoorPath}));
}

TEST_F(SceneSwitch, RejectsAssetsRootRedirectBeforeAndAfterRefresh)
{
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    ASSERT_NO_FATAL_FAILURE(MoveDoor(kSceneA));
    Documents().Select(kDoorPath);

    const auto outside = ConfirmedProject().parent_path() / "Outside";
    const auto assetRoot = AuthoredAssets();
    std::error_code error;
    fs::copy(assetRoot, outside, fs::copy_options::recursive, error);
    ASSERT_FALSE(error) << error.message();
    const auto outsideScene = outside / kFirst.substr(6);
    const auto read = [](const fs::path& path)
    {
        std::ifstream input(path, std::ios::binary);
        EXPECT_TRUE(input);
        return std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    };
    const auto externalBefore = read(outsideScene);
    ASSERT_FALSE(externalBefore.empty());
    std::ofstream(outside / "outside-only.png", std::ios::binary) << "outside";
    const auto parked = ConfirmedProject() / "Parked";
    fs::rename(assetRoot, parked, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink(outside, assetRoot, error);
    constexpr int kPrivilegeNotHeld = 1314;
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
        error.value() == kPrivilegeNotHeld)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();

    const auto save = Documents().OpenScene(kSecond, DirtyChoice::kSave);
    EXPECT_EQ(save.State, EditorOpenState::kRetained);
    ASSERT_TRUE(save.EditFailure);
    EXPECT_EQ(save.EditFailure->Reason, EditErrorReason::kVersionChanged);
    const auto directSave = Documents().Save();
    ASSERT_FALSE(directSave);
    const auto* directIssue = std::get_if<EditError>(&directSave.error());
    ASSERT_NE(directIssue, nullptr);
    EXPECT_EQ(directIssue->Reason, EditErrorReason::kVersionChanged);
    EXPECT_EQ(read(outsideScene), externalBefore);
    const auto open = Documents().OpenScene(kSecond, DirtyChoice::kDiscard);
    EXPECT_EQ(open.State, EditorOpenState::kRetained);
    ASSERT_TRUE(open.EditFailure);

    const auto refresh = Assets().RefreshAuthor(*Assets().Author());
    ASSERT_FALSE(refresh);
    EXPECT_TRUE(Assets().Disk().Stale);
    EXPECT_NE(Assets().FindEntry(kSecond), nullptr);
    EXPECT_EQ(Assets().FindEntry(kMissing), nullptr);
    EXPECT_TRUE(Assets().Search("outside-only.png").empty());
    const auto afterRefresh = Documents().OpenScene(kSecond, DirtyChoice::kDiscard);
    EXPECT_EQ(afterRefresh.State, EditorOpenState::kRetained);
    ASSERT_TRUE(afterRefresh.AssetFailure);
    EXPECT_EQ(afterRefresh.AssetFailure->Reason, AssetIssueReason::kInvalidPath);
    EXPECT_EQ(Documents().Root(), kSceneA);
    EXPECT_EQ(Documents().Selection(), kDoorPath);
    EXPECT_TRUE(Documents().Workspace()->IsDirty(kSceneA));
    const auto edited = Documents().Workspace()->Read(kSceneA);
    ASSERT_TRUE(edited);
    EXPECT_EQ(std::get<std::string>(edited->Nodes.front().Components.front().Fields.front().Value.Data),
              kEditedPosition);
    EXPECT_EQ(read(outsideScene), externalBefore);

    ASSERT_TRUE(fs::remove(assetRoot, error));
    ASSERT_FALSE(error) << error.message();
    fs::rename(parked, assetRoot, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(Assets().RefreshAuthor(*Assets().Author()));
    ASSERT_TRUE(Documents().Save());
    EXPECT_NE(read(assetRoot / kFirst.substr(6)), externalBefore);
    EXPECT_EQ(read(outsideScene), externalBefore);

    // 挂载根必须保持同一实体，项目内的目录链接也不能扩大写入授权。
    ASSERT_TRUE(Documents().Close());
    fs::rename(assetRoot, parked, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink(parked.filename(), assetRoot, error);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(Assets().RefreshAuthor(*Assets().Author()));
    EXPECT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kRetained);
    // 重新读取策略后允许浏览项目内部别名，写入仍只授权实体 Assets。
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(Assets(), ConfirmedProject()));
    ASSERT_EQ(Documents().OpenScene(kFirst, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    EXPECT_FALSE(Documents().Save());
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::editor
