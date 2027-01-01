#include "AssetRegistryFixture.h"
#include "AssetRegistryView.h"
#include "AssetWorkspace.h"
#include "EditorAssetIndex.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <InputMapping.h>
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::asset_tools::test
{
namespace
{
class AssetRegistryParity : public AssetWorkspace
{
};

constexpr std::string_view kManifest = "[project]\nid='00000000000000000000000000000001'\n";
constexpr std::string_view kPolicy = R"({
    "version":1,
    "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false},
              {"virtualPrefix":"/Plugins/extra","physicalRoot":"Plugin","owner":"extra","readOnly":false},
              {"virtualPrefix":"/Engine","physicalRoot":"Engine","owner":"engine","readOnly":false}],
    "owners":[{"id":"game","domain":"Project","dependencies":[
        {"id":"extra","domain":"ProjectPlugin","requirement":"Required"}]},
        {"id":"extra","domain":"ProjectPlugin"},{"id":"engine","domain":"Engine"}],
    "initialMappings":[{"id":"00000000000000000000000000003000","priority":5},
                       {"id":"00000000000000000000000000003001","priority":9}],
    "cook":{"roots":["00000000000000000000000000001000"],"alwaysCookTags":["Game.Wall"]},
    "renderDefaults":{"consumers":["baseColor"],"overrides":{"baseColor":"00000000000000000000000000005000"},
                      "optionalTextures":["00000000000000000000000000005001"]},
    "cache":{"mode":"readWrite","analysisDirectory":"Blocked/Cache"}
})";

void PrepareAuthor(const fs::path& root)
{
    WriteOriginFixture(root / "Assets");
    WriteAssetFixture(root / "Assets/Input/Second.input", ReplaceFixtureValue(kInputDocument, "3000", "3001"));
    WriteAssetFixture(root / "Assets/Textures/brick.png.meta", R"({"version":1,
        "asset":"00000000000000000000000000005000","importer":"BaseColorTexture",
        "tags":["Game.Wall"],"preset":"00000000000000000000000000007001","settings":{}})");
    WriteAssetFixture(root / "Assets/Texture.importpreset", R"({"version":1,
        "asset":"00000000000000000000000000007001","importer":"BaseColorTexture",
        "settings":{"maxSize":4096},"platforms":{"Android":{"maxSize":2048}}})");
    WriteAssetFixture(root / "Plugin/Brick.png", "plugin");
    WriteAssetFixture(root / "Plugin/Brick.png.meta", ReplaceFixtureValue(kOriginTileMeta, "5001", "5100"));
    WriteAssetFixture(root / "Engine/Fallback.png", "engine");
    WriteAssetFixture(root / "Engine/Fallback.png.meta", ReplaceFixtureValue(kOriginTileMeta, "5001", "5200"));
    WriteAssetFixture(root / "Blocked", "不能在普通文件下创建缓存");
    WriteAssetFixture(root / "Project.toml", kManifest);
    WriteAssetFixture(root / "AssetStage.json", kPolicy);
}

void ExpectParity(const RefreshResult& tool, const editor::EditorAssetIndex& index)
{
    const auto& disk = index.Disk();
    ASSERT_TRUE(tool.Snapshot);
    ASSERT_TRUE(disk.Snapshot);
    EXPECT_EQ(tool.Issues, disk.Issues);
    const auto sources = tool.Snapshot->FindSources();
    ASSERT_EQ(index.Entries().size(), sources.size());
    for (const auto* source : sources)
    {
        const auto& analysis = source->Analysis;
        SCOPED_TRACE(analysis.Key);
        const auto* entry = index.FindEntry(analysis.Key);
        ASSERT_NE(entry, nullptr);
        EXPECT_EQ(entry->Id, analysis.Id);
        EXPECT_EQ(entry->Kind, analysis.Kind);
        EXPECT_EQ(entry->Status, source->Status);
        EXPECT_EQ(entry->Issues, analysis.Issues);
        EXPECT_EQ(entry->Tags, analysis.Tags);
        const auto& size = entry->EffectiveSettings.MaxSize;
        const auto& expected = analysis.EffectiveSettings.MaxSize;
        ASSERT_EQ(size.has_value(), expected.has_value());
        if (expected)
        {
            EXPECT_EQ(size->Value, expected->Value);
            EXPECT_EQ(size->Layer, expected->Layer);
            EXPECT_EQ(size->Key, expected->Key);
            EXPECT_EQ(size->Location, expected->Location);
        }
        const auto* actual = disk.Snapshot->FindSourceAt(analysis.Key);
        ASSERT_NE(actual, nullptr);
        EXPECT_EQ(actual->Analysis.Products, analysis.Products);
        EXPECT_EQ(actual->Analysis.References, analysis.References);
        for (const auto& product : analysis.Products)
        {
            EXPECT_TRUE(std::ranges::equal(tool.Snapshot->EffectiveReferences(product.Id),
                                           disk.Snapshot->EffectiveReferences(product.Id)));
        }
    }
}

TEST_F(AssetRegistryParity, AuthorPolicy)
{
    const auto& root = WorkspaceRoot();
    ASSERT_NO_FATAL_FAILURE(PrepareAuthor(root));
    AssetTree before;
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(root, before));
    auto decoded = ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Android");
    ASSERT_TRUE(decoded) << decoded.error().Reason;
    const auto project = std::move(*decoded);
    EXPECT_EQ(project.ProjectId().Low, 1U);
    auto scan = project.Scan();
    ASSERT_EQ(scan.Mounts.size(), 3U);
    EXPECT_TRUE(std::ranges::all_of(scan.Mounts, &AssetMount::ReadOnly));
    ASSERT_EQ(scan.Analysis.InitialMappings.size(), 2U);
    EXPECT_EQ(scan.Analysis.InitialMappings.front().Priority, 5);
    EXPECT_EQ(scan.Analysis.InitialMappings.back().Priority, 9);
    ASSERT_EQ(project.Selection().AlwaysCook.Tags.size(), 1U);
    EXPECT_EQ(project.Selection().AlwaysCook.Tags.front().Tag, "Game.Wall");
    ASSERT_EQ(project.Selection().DefaultResources.size(), 1U);
    EXPECT_EQ(project.Selection().DefaultResources.front().Asset.Low, 0x5000U);
    EXPECT_TRUE(project.RenderDefaults().OptionalTextures.contains(ProductId{.Asset = {.Low = 0x5001}}));
    ASSERT_NE(scan.Analysis.Domains, nullptr);
    ASSERT_FALSE(scan.Analysis.Domains->Owners.empty());
    ASSERT_EQ(scan.Analysis.Domains->Owners.front().Dependencies.size(), 1U);
    EXPECT_EQ(scan.Analysis.Domains->Owners.front().Dependencies.front().Target.Id, "extra");
    AssetRegistry tool;
    scan.Cache = {};
    const auto result = tool.Refresh(scan);
    ASSERT_TRUE(result.Issues.empty()) << result.Issues.front().Reason;
    editor::EditorAssetIndex index;
    ASSERT_TRUE(index.RefreshAuthor(project));
    EXPECT_EQ(index.Disk().Cache.Write, AssetCacheWrite::kReadOnly);
    ASSERT_NO_FATAL_FAILURE(ExpectParity(result, index));
    const auto matches = index.Search("BRICK.png");
    ASSERT_EQ(matches.size(), 2U);
    EXPECT_EQ(matches.front().Key, "/Game/textures/brick.png");
    EXPECT_EQ(matches.back().Key, "/Plugins/extra/brick.png");
    const auto& maxSize = matches.front().EffectiveSettings.MaxSize;
    ASSERT_TRUE(maxSize.has_value());
    if (maxSize)
    {
        EXPECT_EQ(maxSize->Value, 2048U);
        EXPECT_EQ(maxSize->Layer, SettingLayer::kPresetTarget);
    }
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(root, after));
    const auto afterWrites =
        std::ranges::count_if(after,
                              [&](const auto& item)
                              {
                                  const auto original = before.find(item.first);
                                  return original == before.end() || original->second != item.second;
                              });
    EXPECT_EQ(after, before);
    EXPECT_EQ(afterWrites, 0U);

    const auto initial = index.Epoch();
    index.Invalidate();
    EXPECT_GT(index.Epoch(), initial);
    EXPECT_FALSE(index.Disk().CanCheckDeletion());
    ASSERT_TRUE(index.RefreshAuthor(project));
    const auto other = ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Windows");
    ASSERT_TRUE(other);
    const auto previous = index.Disk().Snapshot;
    const auto epoch = index.Epoch();
    std::error_code error;
    fs::rename(root / "Plugin", root / "Absent", error);
    ASSERT_FALSE(error);
    EXPECT_FALSE(index.RefreshAuthor(*other));
    ASSERT_NE(index.Author(), nullptr);
    EXPECT_EQ(index.Author()->ProjectId(), project.ProjectId());
    EXPECT_EQ(index.Author()->Scan().Analysis.Target, "Android");
    const auto& stale = index.Disk();
    EXPECT_TRUE(stale.Stale);
    EXPECT_FALSE(stale.CanCheckDeletion());
    EXPECT_EQ(stale.Snapshot, previous);
    EXPECT_GT(index.Epoch(), epoch);
    EXPECT_EQ(index.Search("brick.png").size(), 2U);
    fs::rename(root / "Absent", root / "Plugin", error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(index.RefreshAuthor(project));
    EXPECT_TRUE(index.Disk().CanCheckDeletion());
}

TEST_F(AssetRegistryParity, AuthorDiagnostics)
{
    const auto& root = WorkspaceRoot();
    ASSERT_NO_FATAL_FAILURE(PrepareAuthor(root));
    const auto project = ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Android");
    ASSERT_TRUE(project);
    editor::EditorAssetIndex index;
    AssetRegistry tool;
    WriteAssetFixture(root / "Plugin/Brick.png.meta", kOriginTileMeta);
    WriteAssetFixture(root / "Assets/Missing.png", "unpaired");
    WriteAssetFixture(root / "Assets/Bad.material", "{");
    ASSERT_TRUE(index.RefreshAuthor(*project));
    ASSERT_NO_FATAL_FAILURE(ExpectParity(tool.Refresh(project->Scan()), index));
    EXPECT_EQ(index.Disk().Snapshot->FindSource({.Low = 0x5001}).size(), 2U);
    ASSERT_NE(index.FindEntry("/Game/textures/tile.png"), nullptr);
    EXPECT_EQ(index.FindEntry("/Game/textures/tile.png")->Status, AssetStatus::kConflict);
    ASSERT_NE(index.FindEntry("/Game/missing.png"), nullptr);
    EXPECT_EQ(index.FindEntry("/Game/missing.png")->Build, editor::AssetBuildState::kBlocked);
    EXPECT_EQ(index.FindEntry("/Game/missing.png")->Status, AssetStatus::kInvalid);
    ASSERT_NE(index.FindEntry("/Game/bad.material"), nullptr);
    EXPECT_FALSE(index.FindEntry("/Game/bad.material")->Issues.empty());
    std::error_code error;
    fs::rename(root / "Assets/Textures", root / "Textures", error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(index.RefreshAuthor(*project));
    ASSERT_NE(index.FindEntry("/Game/materials/brick.material"), nullptr);
    EXPECT_FALSE(index.FindEntry("/Game/materials/brick.material")->Issues.empty());
    fs::rename(root / "Textures", root / "Assets/Textures", error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(index.RefreshAuthor(*project));
    ASSERT_NE(index.FindEntry("/Game/materials/brick.material"), nullptr);
    EXPECT_TRUE(index.FindEntry("/Game/materials/brick.material")->Issues.empty());
}

TEST_F(AssetRegistryParity, UnverifiedProvider)
{
    const auto& root = WorkspaceRoot();
    ASSERT_NO_FATAL_FAILURE(PrepareAuthor(root));
    WriteAssetFixture(
        root / "AssetStage.json",
        ReplaceFixtureValue(kPolicy, R"("version":1)", R"("version":1,"externalProducts":["/Game/provider.json"])"));
    editor::EditorAssetIndex index;
    {
        const auto project = ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Android");
        ASSERT_TRUE(project);
        ASSERT_TRUE(index.RefreshAuthor(*project));
    }
    ASSERT_NE(index.Author(), nullptr);
    EXPECT_TRUE(index.Author()->RequiresExternalValidation());
    EXPECT_EQ(index.Search("brick.png").size(), 2U);
    EXPECT_FALSE(index.Disk().Stale);
    EXPECT_FALSE(index.Disk().CanCheckDeletion());
    ASSERT_FALSE(index.Disk().GlobalIssues.empty());
    EXPECT_EQ(index.Disk().GlobalIssues.front().Category, AssetIssueCategory::kInvalidExternalDeclaration);
    index.Invalidate();
    EXPECT_TRUE(index.Disk().Stale);
    EXPECT_FALSE(index.Disk().CanCheckDeletion());
}

TEST_F(AssetRegistryParity, InvalidPolicy)
{
    const auto root = WorkspaceRoot() / "Game";
    ASSERT_NO_FATAL_FAILURE(PrepareAuthor(root));
    const auto read = [&] { return ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Windows"); };
    WriteAssetFixture(WorkspaceRoot() / "Outside/file", "unmounted");
    WriteAssetFixture(root / "AssetStage.json", ReplaceFixtureValue(kPolicy, "Assets", "../Outside"));
    EXPECT_FALSE(read());
    WriteAssetFixture(root / "Assets/bad.json", "{");
    WriteAssetFixture(root / "AssetStage.json",
                      ReplaceFixtureValue(kPolicy, R"("version":1)", R"("version":1,"sceneSchema":"/Game/bad.json")"));
    EXPECT_FALSE(read());
    WriteAssetFixture(root / "AssetStage.json", kPolicy);
    WriteAssetFixture(root / "Project.toml", ReplaceFixtureValue(kManifest, "01'", "00'"));
    EXPECT_FALSE(read());
}

TEST_F(AssetRegistryParity, DiskView)
{
    const auto root = WorkspaceRoot() / "Assets";
    const auto cache = WorkspaceRoot() / "Build" / "AssetDatabase";
    const RegistryFixtureInputs inputs(root);
    const auto request = inputs.Request({.Directory = cache, .Access = AssetCacheAccess::kBuildToolWrite});
    editor::AssetRegistryView view;
    ASSERT_NO_FATAL_FAILURE(
        ExerciseRegistryFixture(root,
                                [&](RegistryFixtureState state)
                                {
                                    AssetTree before;
                                    AssetTree after;
                                    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), before));
                                    const auto result = view.Refresh(request);
                                    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), after));
                                    EXPECT_EQ(before, after);
                                    EXPECT_EQ(result.Cache.Read, AssetCacheRead::kMissing);
                                    EXPECT_EQ(result.Cache.Write, AssetCacheWrite::kReadOnly);
                                    EXPECT_TRUE(result.Cache.HitKeys.empty());
                                    ASSERT_NO_FATAL_FAILURE(ExpectRegistryView(result, state));
                                }));

    auto unconfigured = request;
    unconfigured.Analysis.Domains = nullptr;
    const auto result = view.Refresh(unconfigured);
    EXPECT_TRUE(std::ranges::any_of(result.GlobalIssues,
                                    [](const AssetIssue& issue)
                                    {
                                        return issue.Category == AssetIssueCategory::kInvalidDomain &&
                                               issue.Key == "/Game" && issue.Location == "/owner";
                                    }));
}
} // namespace
} // namespace pg::asset_tools::test
