#include "AssetFixture.h"
#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <gtest/gtest.h>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::asset_tools::detail
{
struct RegistryRefreshAccess
{
    [[nodiscard]] static RefreshResult RefreshScanned(AssetRegistry& registry, ScanResult scan)
    {
        return registry.RefreshScanned(std::move(scan), {});
    }
};
} // namespace pg::asset_tools::detail

namespace pg::asset_tools::test
{
namespace
{
using AssetRegistry = AssetWorkspace;

constexpr AssetId kBrickId{.Low = 0x5000};
constexpr AssetId kMissingTextureId{.Low = 0x7000};
constexpr std::string_view kTextureMeta = R"({"version":1,"asset":"00000000000000000000000000005000",
    "tags":["Environment.Building"],"importer":"BaseColorTexture","settings":{}})";
constexpr std::string_view kDuplicatedMaterial =
    R"({"version":1,"asset":"00000000000000000000000000005000","baseColorTexture":"00000000000000000000000000007000"})";
constexpr std::string_view kAnotherMaterial =
    R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":"00000000000000000000000000007000"})";
constexpr std::string_view kMeshMeta =
    R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})";

TEST_F(AssetRegistry, Conflicts)
{
    const auto game = WorkspaceRoot() / "Game";
    const auto engine = WorkspaceRoot() / "Engine";
    std::array mounts{
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = game, .Owner = "game"},
        AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = engine, .Owner = "engine"},
    };
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Brick.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Brick.png.meta", kTextureMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Floor.material", kAnotherMaterial));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Broken.scene", "{"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(engine / "Brick.material", kDuplicatedMaterial));

    AssetTree before;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), before));
    asset_tools::AssetRegistry registry;
    const auto result = registry.Refresh({.Mounts = mounts});
    ASSERT_TRUE(result.Snapshot);
    EXPECT_FALSE(result.Stale);
    EXPECT_FALSE(result.CanCheckDeletion());
    const auto& snapshot = *result.Snapshot;
    const auto sources = snapshot.FindSource(kBrickId);
    ASSERT_EQ(sources.size(), 2U);
    EXPECT_EQ(sources.front()->Analysis.Key, "/Engine/brick.material");
    EXPECT_EQ(sources.back()->Analysis.Key, "/Game/brick.png");
    EXPECT_EQ(sources.front()->Status, AssetStatus::kConflict);
    EXPECT_EQ(sources.back()->Status, AssetStatus::kConflict);
    const auto products = snapshot.FindProduct({.Asset = kBrickId});
    ASSERT_EQ(products.size(), 2U);
    EXPECT_EQ(products.front().Source, sources.front());
    EXPECT_EQ(products.back().Source, sources.back());
    EXPECT_EQ(products.front().Declaration->Kind, AssetKind::kMaterial);
    EXPECT_EQ(products.back().Declaration->Kind, AssetKind::kTexture);
    EXPECT_TRUE(snapshot.FindProduct({.Asset = kBrickId, .SubId = 1}).empty());

    EXPECT_EQ(std::ranges::count(result.Issues, AssetIssueCategory::kDuplicateIdentity, &AssetIssue::Category), 2);
    for (const std::string_view key : {"/Engine/brick.material", "/Game/brick.png.meta"})
    {
        EXPECT_TRUE(std::ranges::any_of(result.Issues,
                                        [key](const AssetIssue& issue)
                                        {
                                            return issue.Category == AssetIssueCategory::kDuplicateIdentity &&
                                                   issue.Key == key && issue.Location == "/asset" &&
                                                   issue.RelatedIdentity == decltype(issue.RelatedIdentity){kBrickId};
                                        }));
    }
    ASSERT_EQ(snapshot.FindFile("/Game/broken.scene").size(), 1U);
    const auto* broken = snapshot.FindSourceAt("/Game/broken.scene");
    ASSERT_NE(broken, nullptr);
    EXPECT_EQ(broken->Status, AssetStatus::kInvalid);
    EXPECT_EQ(broken->Analysis.Kind, AssetKind::kScene);
    EXPECT_FALSE(broken->Analysis.Id.IsValid());
    EXPECT_TRUE(snapshot.FindSource(AssetId{}).empty());

    SourceFilter filter{
        .Kind = AssetKind::kTexture,
        .Name = "brick",
        .Status = AssetStatus::kConflict,
        .Tag = "Environment",
    };
    const auto found = snapshot.FindSources(filter);
    ASSERT_EQ(found.size(), 1U);
    EXPECT_EQ(found.front(), sources.back());
    filter.Tag = "Env";
    EXPECT_TRUE(snapshot.FindSources(filter).empty());
    filter.Tag = "Environment";
    filter.IncludeChildTags = false;
    EXPECT_TRUE(snapshot.FindSources(filter).empty());
    filter.Tag = "Environment.Building";
    EXPECT_EQ(snapshot.FindSources(filter).size(), 1U);
    filter.Kind = AssetKind::kScene;
    EXPECT_TRUE(snapshot.FindSources(filter).empty());
    EXPECT_EQ(snapshot.FindSources({.Status = AssetStatus::kInvalid}).size(), 1U);
    EXPECT_EQ(
        snapshot.FindSources({.Kind = AssetKind::kMaterial, .Name = "floor", .Status = AssetStatus::kValid}).size(),
        1U);

    const ProductId unresolved{.Asset = kMissingTextureId};
    EXPECT_TRUE(snapshot.FindProduct(unresolved).empty());
    const auto references = snapshot.FindProductReferencers(unresolved);
    ASSERT_EQ(references.size(), 2U);
    EXPECT_EQ(references.front().Source, sources.front());
    EXPECT_EQ(references.back().Source->Analysis.Key, "/Game/floor.material");
    EXPECT_EQ(references.front().Site->Location, "/baseColorTexture");
    EXPECT_EQ(references.back().Site->Location, "/baseColorTexture");
    EXPECT_TRUE(snapshot.FindSourceReferencers(unresolved.Asset).empty());

    std::ranges::reverse(mounts);
    const auto reversed = registry.Refresh({.Mounts = mounts});
    ASSERT_TRUE(reversed.Snapshot);
    EXPECT_EQ(reversed.Issues, result.Issues);
    const auto reversedSources = reversed.Snapshot->FindSource(kBrickId);
    ASSERT_EQ(reversedSources.size(), sources.size());
    EXPECT_EQ(reversedSources.front()->Analysis.Key, sources.front()->Analysis.Key);
    EXPECT_EQ(reversedSources.back()->Analysis.Key, sources.back()->Analysis.Key);
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), after));
    EXPECT_EQ(before, after);
}

TEST_F(AssetRegistry, RefreshLifetime)
{
    const auto root = WorkspaceRoot() / "Game";
    const auto offline = WorkspaceRoot() / "Offline";
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    const ScanRequest request{.Mounts = mounts};
    asset_tools::AssetRegistry registry;
    const auto unavailable = registry.Refresh(request);
    EXPECT_FALSE(unavailable.Snapshot);
    EXPECT_TRUE(unavailable.Stale);
    EXPECT_FALSE(unavailable.Issues.empty());
    EXPECT_FALSE(unavailable.CanCheckDeletion());

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Brick.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Brick.png.meta", kTextureMeta));
    const auto old = registry.Refresh(request);
    ASSERT_TRUE(old.Snapshot);
    EXPECT_FALSE(old.Stale);
    EXPECT_TRUE(old.Issues.empty());
    EXPECT_TRUE(old.CanCheckDeletion());
    EXPECT_EQ(old.Statistics.FileCount, 2U);
    EXPECT_EQ(old.Statistics.SourceCount, 1U);
    EXPECT_EQ(old.Statistics.ProductCount, 1U);
    EXPECT_EQ(old.Statistics.IssueCount, 0U);
    const auto oldFiles = old.Snapshot->FindFile("/Game/brick.png");
    ASSERT_EQ(oldFiles.size(), 1U);
    const auto oldSources = old.Snapshot->FindSource(kBrickId);
    ASSERT_EQ(oldSources.size(), 1U);

    std::error_code error;
    fs::create_directory(root / "Moved", error);
    ASSERT_FALSE(error) << error.message();
    fs::rename(root / "Brick.png", root / "Moved" / "Brick.png", error);
    ASSERT_FALSE(error) << error.message();
    fs::rename(root / "Brick.png.meta", root / "Moved" / "Brick.png.meta", error);
    ASSERT_FALSE(error) << error.message();
    const auto moved = registry.Refresh(request);
    ASSERT_TRUE(moved.Snapshot);
    EXPECT_NE(moved.Snapshot, old.Snapshot);
    EXPECT_FALSE(moved.Stale);
    EXPECT_TRUE(moved.Snapshot->FindFile("/Game/brick.png").empty());
    EXPECT_EQ(moved.Snapshot->FindFile("/Game/moved/brick.png").size(), 1U);
    EXPECT_TRUE(old.Snapshot->FindFile("/Game/moved/brick.png").empty());
    EXPECT_EQ(oldFiles.front()->OriginalPath, "Brick.png");
    const auto movedSources = moved.Snapshot->FindSource(kBrickId);
    ASSERT_EQ(movedSources.size(), 1U);
    EXPECT_EQ(oldSources.front()->Analysis.Key, "/Game/brick.png");
    EXPECT_EQ(movedSources.front()->Analysis.Key, "/Game/moved/brick.png");
    EXPECT_EQ(movedSources.front()->Analysis.Id, oldSources.front()->Analysis.Id);

    fs::rename(root, offline, error);
    ASSERT_FALSE(error) << error.message();
    const auto interrupted = registry.Refresh(request);
    ASSERT_EQ(interrupted.Snapshot, moved.Snapshot);
    EXPECT_TRUE(interrupted.Stale);
    EXPECT_FALSE(interrupted.Issues.empty());
    EXPECT_FALSE(interrupted.CanCheckDeletion());
    EXPECT_EQ(interrupted.Snapshot->FindSource(kBrickId).size(), 1U);

    fs::rename(offline, root, error);
    ASSERT_FALSE(error) << error.message();
    const auto recovered = registry.Refresh(request);
    ASSERT_TRUE(recovered.Snapshot);
    EXPECT_NE(recovered.Snapshot, moved.Snapshot);
    EXPECT_FALSE(recovered.Stale);
    EXPECT_TRUE(recovered.CanCheckDeletion());
    EXPECT_EQ(recovered.Snapshot->FindSource(kBrickId).size(), 1U);
}

TEST_F(AssetRegistry, PresetResolution)
{
    constexpr AssetId kPresetId{.Low = 0x7001};
    const auto& root = WorkspaceRoot();
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Brick.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Brick.png.meta", ReplaceFixtureValue(kTextureMeta, R"("settings":{})",
                                                     R"("settings":{},"preset":"00000000000000000000000000007001")")));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Textures.importpreset", kPreset));
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Target = "Android"}};
    asset_tools::AssetRegistry registry;
    const auto initial = registry.Refresh(request);
    ASSERT_TRUE(initial.Snapshot);
    ASSERT_TRUE(initial.Issues.empty());
    const auto* brick = initial.Snapshot->FindSourceAt("/Game/brick.png");
    ASSERT_NE(brick, nullptr);
    const auto size = brick->Analysis.EffectiveSettings.MaxSize.value_or(TextureSizeSetting{});
    EXPECT_EQ(size.Value, 2048U);
    EXPECT_EQ(size.Layer, SettingLayer::kPresetTarget);
    const auto references = initial.Snapshot->FindSourceReferencers(kPresetId);
    ASSERT_EQ(references.size(), 1U);
    EXPECT_EQ(references.front().Source, brick);
    EXPECT_EQ(references.front().Site->Key, "/Game/brick.png.meta");
    EXPECT_EQ(references.front().Site->Location, "/preset");
    EXPECT_TRUE(initial.Snapshot->FindProductReferencers({.Asset = kPresetId}).empty());
    EXPECT_EQ(initial.Snapshot->FindFile("/Game/textures.importpreset").size(), 1U);
    EXPECT_EQ(initial.Snapshot->FindFileUsers("/Game/textures.importpreset").size(), 1U);

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Collision.material",
        ReplaceFixtureValue(kAnotherMaterial, "00000000000000000000000000006000", "00000000000000000000000000007001")));
    const auto conflicted = registry.Refresh(request);
    ASSERT_TRUE(conflicted.Snapshot);
    EXPECT_FALSE(conflicted.Stale);
    EXPECT_EQ(conflicted.Snapshot->FindSource(kPresetId).size(), 2U);
    const auto* invalid = conflicted.Snapshot->FindSourceAt("/Game/brick.png");
    ASSERT_NE(invalid, nullptr);
    EXPECT_EQ(invalid->Status, AssetStatus::kInvalid);
    EXPECT_FALSE(invalid->Analysis.EffectiveSettings.MaxSize);
    EXPECT_TRUE(conflicted.Snapshot->FindProduct({.Asset = kBrickId}).empty());
    EXPECT_EQ(conflicted.Snapshot->FindSourceReferencers(kPresetId).size(), 1U);
    EXPECT_EQ(initial.Snapshot->FindProduct({.Asset = kBrickId}).size(), 1U);
}

TEST_F(AssetRegistry, CrossSourceAuxiliaryInputs)
{
    constexpr std::string_view kWithBuffer = R"({"asset":{"version":"2.0"},
        "buffers":[{"uri":"Data.bin","byteLength":4},{"uri":"./Data.bin","byteLength":4}]})";
    const auto& root = WorkspaceRoot();
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Data.bin", "data"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "First.gltf", kWithBuffer));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "First.gltf.meta", kMeshMeta));
    const ScanRequest request{.Mounts = mounts};
    asset_tools::AssetRegistry registry;
    const auto initial = registry.Refresh(request);
    ASSERT_TRUE(initial.Snapshot);
    ASSERT_TRUE(initial.Issues.empty());
    ASSERT_EQ(initial.Snapshot->FindFile("/Game/data.bin").size(), 1U);
    const auto uses = initial.Snapshot->FindFileUsers("/Game/data.bin");
    ASSERT_EQ(uses.size(), 2U);
    EXPECT_EQ(uses.front().Source->Analysis.Key, "/Game/first.gltf");
    EXPECT_EQ(uses.front().Input->Location, "/buffers/0/uri");
    EXPECT_EQ(uses.back().Input->Location, "/buffers/1/uri");

    std::error_code error;
    fs::create_hard_link(root / "Data.bin", root / "Alias.bin", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Second.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Alias.bin","byteLength":4}]})"));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(root / "Second.gltf.meta", ReplaceFixtureValue(kMeshMeta, "00000000000000000000000000004000",
                                                                         "00000000000000000000000000004001")));
    const auto conflicted = registry.Refresh(request);
    ASSERT_TRUE(conflicted.Snapshot);
    EXPECT_FALSE(conflicted.Stale);
    EXPECT_FALSE(conflicted.CanCheckDeletion());
    EXPECT_EQ(std::ranges::count(conflicted.Issues, AssetIssueCategory::kPhysicalAlias, &AssetIssue::Category), 3);
    EXPECT_EQ(conflicted.Snapshot->FindSources({.Status = AssetStatus::kInvalid}).size(), 2U);
    EXPECT_EQ(conflicted.Statistics.ProductCount, 0U);
    EXPECT_EQ(conflicted.Snapshot->FindFileUsers("/Game/data.bin").size(), 2U);
    EXPECT_EQ(conflicted.Snapshot->FindFileUsers("/Game/alias.bin").size(), 1U);
}

TEST_F(AssetRegistry, MissingEnumeratedInput)
{
    const auto& root = WorkspaceRoot();
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Floor.material", kAnotherMaterial));
    asset_tools::AssetRegistry registry;
    const auto initial = registry.Refresh({.Mounts = mounts});
    ASSERT_TRUE(initial.Snapshot);
    ASSERT_TRUE(initial.Issues.empty());
    auto scan = ScanAssets(mounts);
    ASSERT_TRUE(scan.Complete);
    ASSERT_EQ(scan.Files.size(), 1U);

    std::error_code error;
    fs::rename(root / "Floor.material", root / "Floor.offline", error);
    ASSERT_FALSE(error) << error.message();
    const auto result = detail::RegistryRefreshAccess::RefreshScanned(registry, std::move(scan));
    EXPECT_EQ(result.Snapshot, initial.Snapshot);
    EXPECT_TRUE(result.Stale);
    EXPECT_FALSE(result.CanCheckDeletion());
    ASSERT_EQ(result.Issues.size(), 1U);
    EXPECT_EQ(result.Issues.front().Category, AssetIssueCategory::kInputChanged);
    EXPECT_EQ(result.Issues.front().Key, "/Game/floor.material");
}

TEST_F(AssetRegistry, ChangedScannedAuxiliaryInput)
{
    const auto& root = WorkspaceRoot();
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Data.schema.json", "data"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Mesh.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Data.schema.json","byteLength":4}]})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Mesh.gltf.meta", kMeshMeta));
    asset_tools::AssetRegistry registry;
    const auto initial = registry.Refresh({.Mounts = mounts});
    ASSERT_TRUE(initial.Snapshot);
    ASSERT_TRUE(initial.Issues.empty());
    EXPECT_EQ(initial.Snapshot->FindFile("/Game/data.schema.json").size(), 1U);
    auto scan = ScanAssets(mounts);
    ASSERT_TRUE(scan.Complete);
    ASSERT_EQ(scan.Files.size(), 3U);

    std::error_code error;
    ASSERT_TRUE(fs::remove(root / "Data.schema.json", error));
    ASSERT_FALSE(error) << error.message();
    const auto result = detail::RegistryRefreshAccess::RefreshScanned(registry, std::move(scan));
    EXPECT_EQ(result.Snapshot, initial.Snapshot);
    EXPECT_TRUE(result.Stale);
    EXPECT_FALSE(result.CanCheckDeletion());
    ASSERT_EQ(result.Issues.size(), 1U);
    EXPECT_EQ(result.Issues.front().Category, AssetIssueCategory::kInputChanged);
    EXPECT_EQ(result.Issues.front().Key, "/Game/mesh.gltf");
    EXPECT_EQ(result.Issues.front().Location, "/buffers/0/uri");

    const auto missingFromStart = registry.Refresh({.Mounts = mounts});
    ASSERT_TRUE(missingFromStart.Snapshot);
    EXPECT_NE(missingFromStart.Snapshot, initial.Snapshot);
    EXPECT_FALSE(missingFromStart.Stale);
    ASSERT_EQ(missingFromStart.Issues.size(), 1U);
    EXPECT_EQ(missingFromStart.Issues.front().Category, AssetIssueCategory::kUnreadable);
    EXPECT_EQ(missingFromStart.Issues.front().Location, "/buffers/0/uri");
    EXPECT_TRUE(missingFromStart.Snapshot->FindFile("/Game/data.schema.json").empty());
    EXPECT_EQ(missingFromStart.Snapshot->FindSources({.Status = AssetStatus::kInvalid}).size(), 1U);
}
} // namespace
} // namespace pg::asset_tools::test
