#include "AssetWorkspace.h"
#include "EditorProjectFixture.h"
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <EditorAssetIndex.h>
#include <PanguPlatform.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::editor
{
namespace
{
namespace fs = std::filesystem;
using namespace scene;
using AssetIndex = asset_tools::test::AssetWorkspace;

using asset_tools::AssetIssueCategory;
[[nodiscard]] bool HasIssue(const EditorAssetIndex& index, std::string_view key, AssetIssueCategory category)
{
    return std::ranges::any_of(index.Disk().Issues,
                               [&](const auto& issue) { return issue.Key == key && issue.Category == category; });
}

constexpr AssetId kSceneId{.High = 0, .Low = 1};
constexpr AssetId kPrefabId{.High = 0, .Low = 2};
constexpr AssetId kUnrelatedId{.High = 0, .Low = 3};

void Write(const fs::path& path, std::string_view contents)
{
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    ASSERT_FALSE(error);
    std::ofstream output(path, std::ios::binary);
    output << contents;
    output.close();
    ASSERT_TRUE(output);
}

void WriteDocument(const fs::path& path, const SceneDocument& document)
{
    const auto bytes = EncodeDocument(document);
    ASSERT_TRUE(bytes);
    ASSERT_NO_FATAL_FAILURE(Write(path, *bytes));
}

TEST_F(AssetIndex, DiscoverSearchAndRefresh)
{
    const auto& project = WorkspaceRoot();
    const auto root = project / "Assets";
    const auto newMesh = root / "beta" / "new.gltf";
    std::error_code error;
    ASSERT_NO_FATAL_FAILURE(Write(root / "alpha" / "panel.png", ""));
    ASSERT_NO_FATAL_FAILURE(Write(root / "beta" / "panel.png", ""));
    ASSERT_NO_FATAL_FAILURE(Write(root / "broken.scene", "{"));
    ASSERT_NO_FATAL_FAILURE(Write(root / "ignored.txt", ""));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "alpha" / "door.scene",
        {.Asset = kSceneId,
         .Kind = DocumentKind::kScene,
         .Nodes = {},
         .Placements =
             {{.Id = {.High = 0, .Low = 1}, .Asset = kPrefabId, .Kind = PlacementKind::kPrefab, .Parent = {}}},
         .Overrides = {}}));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "beta" / "door.prefab",
        {.Asset = kPrefabId, .Kind = DocumentKind::kPrefab, .Nodes = {}, .Placements = {}, .Overrides = {}}));

    EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(index, project));
    const auto readManifest = [&]
    {
        std::ifstream manifest(project / "Project.toml", std::ios::binary);
        return std::string{std::istreambuf_iterator<char>{manifest}, std::istreambuf_iterator<char>{}};
    };
    const auto original = readManifest();
    ASSERT_FALSE(original.empty());
    EXPECT_EQ(index.Entries().size(), 5U);
    EXPECT_TRUE(std::ranges::is_sorted(index.Entries(), {}, &AssetEntry::Key));
    const auto* scene = index.FindEntry("/Game/alpha/door.scene");
    ASSERT_NE(scene, nullptr);
    EXPECT_EQ(scene->Id, kSceneId);
    const auto prefab = index.Search("door.prefab");
    ASSERT_EQ(prefab.size(), 1U);
    EXPECT_EQ(prefab.front().Id, kPrefabId);
    EXPECT_EQ(prefab.front().Kind, AssetKind::kPrefab);

    const auto textures = index.Search("PANEL.PNG");
    ASSERT_EQ(textures.size(), 2U);
    EXPECT_EQ(textures.front().Key, "/Game/alpha/panel.png");
    EXPECT_EQ(textures.back().Key, "/Game/beta/panel.png");
    EXPECT_EQ(index.Search("beta\\panel").size(), 1U);
    EXPECT_TRUE(index.Search("ignored").empty());

    EXPECT_EQ(index.FindEntry("/Game/missing.scene"), nullptr);
    EXPECT_TRUE(HasIssue(index, "/Game/broken.scene", AssetIssueCategory::kInvalidDocument));
    ASSERT_NO_FATAL_FAILURE(Write(newMesh, ""));
    ASSERT_TRUE(index.RefreshAuthor(*index.Author()));
    EXPECT_EQ(index.Search("new.gltf").size(), 1U);
    const auto saved = project / "Parked";
    fs::rename(root, saved, error);
    ASSERT_FALSE(error);
    EXPECT_FALSE(index.RefreshAuthor(*index.Author()));
    EXPECT_TRUE(index.Disk().Stale);
    EXPECT_EQ(index.Search("new.gltf").size(), 1U);
    ASSERT_NO_FATAL_FAILURE(Write(root, "file"));
    EXPECT_FALSE(index.RefreshAuthor(*index.Author()));
    EXPECT_TRUE(index.Disk().Stale);
    EXPECT_FALSE(index.Disk().CanCheckDeletion());
    ASSERT_TRUE(fs::remove(root, error));
    fs::rename(saved, root, error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(index.RefreshAuthor(*index.Author()));
    EXPECT_FALSE(index.Disk().Stale);
    EXPECT_EQ(readManifest(), original);
}

TEST_F(AssetIndex, DuplicateIdentity)
{
    const auto root = WorkspaceRoot() / "Assets";
    const SceneDocument first{
        .Asset = kSceneId,
        .Kind = DocumentKind::kScene,
        .Nodes = {},
        .Placements = {},
        .Overrides = {},
    };
    auto prefab = first;
    prefab.Kind = DocumentKind::kPrefab;
    auto unrelated = first;
    unrelated.Asset = kUnrelatedId;
    ASSERT_NO_FATAL_FAILURE(WriteDocument(root / "a.scene", first));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(root / "b.prefab", prefab));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(root / "c.scene", unrelated));

    EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(index, root.parent_path()));
    const auto duplicates = index.Disk().Snapshot->FindSource(kSceneId);
    ASSERT_EQ(duplicates.size(), 2U);
    for (const auto* source : duplicates)
    {
        EXPECT_EQ(source->Status, asset_tools::AssetStatus::kConflict);
    }
    EXPECT_TRUE(HasIssue(index, "/Game/a.scene", AssetIssueCategory::kDuplicateIdentity));
    EXPECT_TRUE(HasIssue(index, "/Game/b.prefab", AssetIssueCategory::kDuplicateIdentity));
    ASSERT_NE(index.FindEntry("/Game/c.scene"), nullptr);
    EXPECT_EQ(index.FindEntry("/Game/c.scene")->Id, kUnrelatedId);
}

TEST_F(AssetIndex, RejectsOversizedDocumentWithoutLosingIndependentScene)
{
    const auto root = WorkspaceRoot() / "Assets";
    auto oversized = EncodeDocument(
        {.Asset = kSceneId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}});
    ASSERT_TRUE(oversized);
    oversized->resize(kMaxSceneSourceBytes + 1, ' ');
    ASSERT_NO_FATAL_FAILURE(Write(root / "oversized.scene", *oversized));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe.scene",
        {.Asset = kUnrelatedId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));

    EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(index, root.parent_path()));
    ASSERT_NE(index.FindEntry("/Game/safe.scene"), nullptr);
    EXPECT_EQ(index.FindEntry("/Game/safe.scene")->Id, kUnrelatedId);
    EXPECT_TRUE(HasIssue(index, "/Game/oversized.scene", AssetIssueCategory::kInputTooLarge));
}

TEST_F(AssetIndex, RejectsLinksOutsideAssetRoot)
{
    const auto& project = WorkspaceRoot();
    const auto root = project / "Assets";
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        project / "Outside" / "secret.scene",
        {.Asset = kSceneId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe.scene",
        {.Asset = kUnrelatedId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    std::error_code error;
    const auto outside = fs::absolute(project / "Outside", error);
    ASSERT_FALSE(error);
    const auto link = root / "external";
    EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(index, root.parent_path()));
    fs::create_directory_symlink(outside, link, error);
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
        error == std::errc::not_supported)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();

    EXPECT_FALSE(index.RefreshAuthor(*index.Author()));
    EXPECT_TRUE(index.Disk().Stale);
    EXPECT_TRUE(HasIssue(index, "/Game/external", AssetIssueCategory::kOutsideRoot));
    EXPECT_EQ(index.FindEntry("/Game/external/secret.scene"), nullptr);
    ASSERT_EQ(index.Entries().size(), 1U);
    EXPECT_EQ(index.Entries().front().Key, "/Game/safe.scene");
}

TEST_F(AssetIndex, DiagnosesDanglingLinksOutsideAssetRoot)
{
    const auto& project = WorkspaceRoot();
    const auto root = project / "Assets";
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe" / "valid.scene",
        {.Asset = kUnrelatedId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    std::error_code error;
    const auto outside = fs::absolute(project / "Missing", error);
    ASSERT_FALSE(error);
    ASSERT_FALSE(fs::exists(outside, error));
    ASSERT_FALSE(error);

    const auto fileLink = root / "external.scene";
    const auto directoryLink = root / "external-dir";
    const auto insideLink = root / "inside-dir";
    EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(index, root.parent_path()));
    fs::create_symlink(outside / "secret.scene", fileLink, error);
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
        error == std::errc::not_supported)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink(fs::path{".."} / "Missing", directoryLink, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink("safe", insideLink, error);
    ASSERT_FALSE(error) << error.message();

    EXPECT_FALSE(index.RefreshAuthor(*index.Author()));
    EXPECT_TRUE(index.Disk().Stale);
    EXPECT_TRUE(HasIssue(index, "/Game/external.scene", AssetIssueCategory::kOutsideRoot));
    EXPECT_TRUE(HasIssue(index, "/Game/external-dir", AssetIssueCategory::kOutsideRoot));
    EXPECT_EQ(index.FindEntry("/Game/external-dir/secret.scene"), nullptr);
    EXPECT_EQ(index.FindEntry("/Game/external.scene"), nullptr);
    EXPECT_FALSE(index.Disk().CanCheckDeletion());
    EXPECT_NE(index.FindEntry("/Game/safe/valid.scene"), nullptr);
}

#if PG_PLATFORM_LINUX || PG_PLATFORM_APPLE
TEST_F(AssetIndex, DoesNotIndexDanglingAliasOfExistingScene)
{
    const auto root = WorkspaceRoot() / "Assets";
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe.scene",
        {.Asset = kSceneId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    std::error_code error;
    const auto alias = root / "alias.scene";
    EditorAssetIndex index;
    ASSERT_NO_FATAL_FAILURE(test::PrepareEditorProject(index, root.parent_path()));
    fs::create_symlink("missing/../safe.scene", alias, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_FALSE(fs::exists(alias, error));
    ASSERT_FALSE(error);

    EXPECT_FALSE(index.RefreshAuthor(*index.Author()));
    EXPECT_TRUE(index.Disk().Stale);
    EXPECT_TRUE(index.Search("alias.scene").empty());
    ASSERT_NE(index.FindEntry("/Game/safe.scene"), nullptr);
    EXPECT_EQ(index.FindEntry("/Game/safe.scene")->Id, kSceneId);
    EXPECT_TRUE(HasIssue(index, "/Game/alias.scene", AssetIssueCategory::kUnreadable));
}
#endif
} // namespace
} // namespace pg::editor
