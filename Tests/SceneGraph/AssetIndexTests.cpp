#include <EditorAssetIndex.h>
#include <PanguPlatform.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>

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
#include <vector>

namespace pg::editor
{
namespace
{
namespace fs = std::filesystem;
using namespace scene;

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

TEST(AssetIndex, DiscoverSearchAndRefresh)
{
    const fs::path project = "DiscoveryProject";
    const auto root = project / "Assets";
    constexpr std::string_view kManifest = "[project]\nname = \"Discovery\"\n";
    const auto newMesh = root / "beta" / "new.gltf";
    std::error_code error;
    fs::remove(newMesh, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Write(project / "Project.toml", kManifest));
    ASSERT_NO_FATAL_FAILURE(Write(root / "alpha" / "panel.png", ""));
    ASSERT_NO_FATAL_FAILURE(Write(root / "beta" / "panel.png", ""));
    ASSERT_NO_FATAL_FAILURE(Write(root / "broken.scene.json", "{"));
    ASSERT_NO_FATAL_FAILURE(Write(root / "ignored.txt", ""));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "alpha" / "door.scene.json",
        {.Asset = kSceneId,
         .Kind = DocumentKind::kScene,
         .Nodes = {},
         .Placements =
             {{.Id = {.High = 0, .Low = 1}, .Asset = kPrefabId, .Kind = PlacementKind::kPrefab, .Parent = {}}},
         .Overrides = {}}));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "beta" / "door.prefab.json",
        {.Asset = kPrefabId, .Kind = DocumentKind::kPrefab, .Nodes = {}, .Placements = {}, .Overrides = {}}));

    const std::array declared{
        DeclaredAsset{.Key = "./missing.scene.json", .Kind = AssetKind::kScene},
        DeclaredAsset{.Key = "beta\\panel.png", .Kind = AssetKind::kTexture},
    };
    EditorAssetIndex index;
    ASSERT_TRUE(index.Refresh(root, declared));
    EXPECT_EQ(index.Entries().size(), 6U);
    EXPECT_TRUE(std::ranges::is_sorted(index.Entries(), {}, &AssetEntry::Key));
    const auto scene = index.FindScene("./alpha\\door.scene.json");
    ASSERT_TRUE(scene);
    EXPECT_EQ(*scene, kSceneId);
    const auto prefab = index.Search("door.prefab");
    ASSERT_EQ(prefab.size(), 1U);
    EXPECT_EQ(prefab.front().Id, kPrefabId);
    EXPECT_EQ(prefab.front().Kind, AssetKind::kPrefab);

    const auto textures = index.Search("PANEL.PNG");
    ASSERT_EQ(textures.size(), 2U);
    EXPECT_EQ(textures.front().Key, "alpha/panel.png");
    EXPECT_EQ(textures.back().Key, "beta/panel.png");
    EXPECT_EQ(index.Search("beta\\panel").size(), 1U);
    EXPECT_TRUE(index.Search("ignored").empty());

    const auto missing = index.FindScene("missing.scene.json");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().Reason, AssetIssueReason::kMissing);
    const auto missingEntries = index.Search("missing.scene.json");
    ASSERT_EQ(missingEntries.size(), 1U);
    EXPECT_FALSE(missingEntries.front().Exists);
    const auto broken = index.FindScene("broken.scene.json");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().Reason, AssetIssueReason::kInvalidDocument);

    ASSERT_NO_FATAL_FAILURE(Write(newMesh, ""));
    ASSERT_TRUE(index.Refresh(root, declared));
    EXPECT_EQ(index.Search("new.gltf").size(), 1U);
    const auto missingRoot = index.Refresh(root / "nonexistent-directory", {});
    ASSERT_FALSE(missingRoot);
    const auto missingCode = missingRoot.error().Native();
    if (!missingCode)
    {
        FAIL() << "Missing native filesystem error";
    }
    EXPECT_NE(missingCode->Value, 0);
    const auto fileRoot = index.Refresh(root / "ignored.txt", {});
    ASSERT_FALSE(fileRoot);
    ASSERT_TRUE(fileRoot.error().Native());
    EXPECT_NE(fileRoot.error().Native(), missingRoot.error().Native());
    const auto invalidProject = fs::absolute(project / "NotADirectory");
    ASSERT_NO_FATAL_FAILURE(Write(invalidProject / "Assets", "file"));
    const auto projectScan = index.RefreshProject(invalidProject, {});
    ASSERT_FALSE(projectScan);
    EXPECT_EQ(projectScan.error().Native, fileRoot.error().Native());
    EXPECT_EQ(index.Search("new.gltf").size(), 1U);
    EXPECT_EQ(index.Issues().size(), 2U);

    std::ifstream manifest(project / "Project.toml", std::ios::binary);
    ASSERT_TRUE(manifest);
    const std::string contents{std::istreambuf_iterator<char>{manifest}, std::istreambuf_iterator<char>{}};
    EXPECT_EQ(contents, kManifest);
}

TEST(AssetIndex, DuplicateIdentity)
{
    const fs::path root = "Duplicates";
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
    ASSERT_NO_FATAL_FAILURE(WriteDocument(root / "a.scene.json", first));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(root / "b.prefab.json", prefab));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(root / "c.scene.json", unrelated));

    EditorAssetIndex index;
    ASSERT_TRUE(index.Refresh(root, {}));
    const auto duplicate = index.FindScene("a.scene.json");
    ASSERT_FALSE(duplicate);
    const auto& issue = duplicate.error();
    EXPECT_EQ(issue.Reason, AssetIssueReason::kDuplicateIdentity);
    EXPECT_EQ(issue.Id, kSceneId);
    EXPECT_EQ(issue.Paths.size(), 2U);
    EXPECT_EQ(issue.Paths, (std::vector<std::string>{"a.scene.json", "b.prefab.json"}));
    const auto found = index.FindScene("c.scene.json");
    ASSERT_TRUE(found);
    EXPECT_EQ(*found, kUnrelatedId);
}

TEST(AssetIndex, RejectsOversizedDocumentWithoutLosingIndependentScene)
{
    const fs::path root = "DocumentSize";
    auto oversized = EncodeDocument(
        {.Asset = kSceneId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}});
    ASSERT_TRUE(oversized);
    oversized->resize(kMaxSceneSourceBytes + 1, ' ');
    ASSERT_NO_FATAL_FAILURE(Write(root / "oversized.scene.json", *oversized));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe.scene.json",
        {.Asset = kUnrelatedId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));

    EditorAssetIndex index;
    ASSERT_TRUE(index.Refresh(root, {}));
    const auto safe = index.FindScene("safe.scene.json");
    ASSERT_TRUE(safe);
    EXPECT_EQ(*safe, kUnrelatedId);
    const auto rejected = index.FindScene("oversized.scene.json");
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().Reason, AssetIssueReason::kUnreadable);
    EXPECT_EQ(rejected.error().Paths, std::vector<std::string>{"oversized.scene.json"});
}

TEST(AssetIndex, RejectsLinksOutsideAssetRoot)
{
    const fs::path project = "LinkedProject";
    const auto root = project / "Assets";
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        project / "Outside" / "secret.scene.json",
        {.Asset = kSceneId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe.scene.json",
        {.Asset = kUnrelatedId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    std::error_code error;
    const auto outside = fs::absolute(project / "Outside", error);
    ASSERT_FALSE(error);
    const auto link = root / "external";
    fs::remove(link, error);
    ASSERT_FALSE(error);
    fs::create_directory_symlink(outside, link, error);
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
        error == std::errc::not_supported)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();

    EditorAssetIndex index;
    ASSERT_TRUE(index.Refresh(root, {}));
    const auto unlistedEscape = index.FindScene("external/secret.scene.json");
    ASSERT_FALSE(unlistedEscape);
    EXPECT_EQ(unlistedEscape.error().Reason, AssetIssueReason::kOutsideRoot);

    const std::array declared{DeclaredAsset{.Key = "external/secret.scene.json", .Kind = AssetKind::kScene}};
    ASSERT_TRUE(index.Refresh(root, declared));
    const auto escaped = index.FindScene("external/secret.scene.json");
    ASSERT_FALSE(escaped);
    EXPECT_EQ(escaped.error().Reason, AssetIssueReason::kOutsideRoot);
    ASSERT_EQ(index.Entries().size(), 1U);
    EXPECT_EQ(index.Entries().front().Key, "safe.scene.json");
    EXPECT_TRUE(index.FindScene("safe.scene.json"));
}

TEST(AssetIndex, DiagnosesDanglingLinksOutsideAssetRoot)
{
    const fs::path project = "DanglingProject";
    const auto root = project / "Assets";
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe" / "valid.scene.json",
        {.Asset = kUnrelatedId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    std::error_code error;
    const auto outside = fs::absolute(project / "Missing", error);
    ASSERT_FALSE(error);
    ASSERT_FALSE(fs::exists(outside, error));
    ASSERT_FALSE(error);

    const auto fileLink = root / "external.scene.json";
    const auto directoryLink = root / "external-dir";
    const auto insideLink = root / "inside-dir";
    fs::remove(fileLink, error);
    ASSERT_FALSE(error);
    fs::remove(directoryLink, error);
    ASSERT_FALSE(error);
    fs::remove(insideLink, error);
    ASSERT_FALSE(error);
    fs::create_symlink(outside / "secret.scene.json", fileLink, error);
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

    EditorAssetIndex index;
    const std::array declared{DeclaredAsset{.Key = "external-dir/secret.scene.json", .Kind = AssetKind::kScene}};
    ASSERT_TRUE(index.Refresh(root, declared));
    EXPECT_TRUE(index.FindScene("safe/valid.scene.json"));
    EXPECT_TRUE(index.Search("inside-dir").empty());
    const auto file = index.FindScene("external.scene.json");
    ASSERT_FALSE(file);
    EXPECT_EQ(file.error().Reason, AssetIssueReason::kOutsideRoot);
    EXPECT_EQ(file.error().Paths, std::vector<std::string>{"external.scene.json"});
    const auto nested = index.FindScene("external-dir/secret.scene.json");
    ASSERT_FALSE(nested);
    EXPECT_EQ(nested.error().Reason, AssetIssueReason::kOutsideRoot);
    EXPECT_EQ(nested.error().Paths, std::vector<std::string>{"external-dir/secret.scene.json"});
    ASSERT_TRUE(index.Refresh(root, {}));
    const auto unlisted = index.FindScene("external-dir/secret.scene.json");
    ASSERT_FALSE(unlisted);
    EXPECT_EQ(unlisted.error().Reason, AssetIssueReason::kOutsideRoot);
    EXPECT_EQ(unlisted.error().Paths, std::vector<std::string>{"external-dir"});
}

#if PG_PLATFORM_LINUX || PG_PLATFORM_APPLE
TEST(AssetIndex, DoesNotIndexDanglingAliasOfExistingScene)
{
    const fs::path root = "DanglingAliasProject/Assets";
    ASSERT_NO_FATAL_FAILURE(WriteDocument(
        root / "safe.scene.json",
        {.Asset = kSceneId, .Kind = DocumentKind::kScene, .Nodes = {}, .Placements = {}, .Overrides = {}}));
    std::error_code error;
    const auto alias = root / "alias.scene.json";
    fs::remove(alias, error);
    ASSERT_FALSE(error);
    fs::create_symlink("missing/../safe.scene.json", alias, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_FALSE(fs::exists(alias, error));
    ASSERT_FALSE(error);

    EditorAssetIndex index;
    ASSERT_TRUE(index.Refresh(root, {}));
    EXPECT_TRUE(index.Search("alias.scene.json").empty());
    const auto safe = index.FindScene("safe.scene.json");
    ASSERT_TRUE(safe) << static_cast<int>(safe.error().Reason);
    EXPECT_EQ(*safe, kSceneId);

    const std::array declared{DeclaredAsset{.Key = "alias.scene.json", .Kind = AssetKind::kScene}};
    ASSERT_TRUE(index.Refresh(root, declared));
    const auto missing = index.Search("alias.scene.json");
    ASSERT_EQ(missing.size(), 1U);
    EXPECT_FALSE(missing.front().Exists);
    EXPECT_FALSE(missing.front().Id.IsValid());
    EXPECT_TRUE(index.FindScene("safe.scene.json"));
}
#endif
} // namespace
} // namespace pg::editor
