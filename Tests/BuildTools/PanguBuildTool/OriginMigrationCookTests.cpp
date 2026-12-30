#include "AssetMigration.h"
#include "AssetRegistryFixture.h"
#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "MigrationDocuments.h"
#include "MigrationFixture.h"
#include "PathEncoding.h"
#include "SceneRecipeCodec.h"
#include "StageBatch.h"
#include "StageCommand.h"

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <SceneContentTypes.h>
#include <TestWorkspace.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace pg::build::test
{
namespace
{

void CheckScene(const deployment::DeploymentView& view, const MigrationPlan& plan)
{
    const auto block =
        deployment::ReadBlock(view, {.Owner = deployment::ProductKey{.Asset = "00000000000000000000000000001000"}});
    ASSERT_TRUE(block);
    // libc++ 没有 char_traits<std::byte>，用 char 借用完整的二进制块。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view bytes{reinterpret_cast<const char*>(block->data()), block->size()};
    const auto wire = Json::from_cbor(bytes, true, false);
    ASSERT_TRUE(wire.is_array());
    ASSERT_EQ(wire.size(), 4U);
    const auto recipe = scene::detail::DecodeSceneRecipe(wire.at(2).get_ref<const std::string&>());
    ASSERT_TRUE(recipe);
    const auto& sites = wire.at(3);
    ASSERT_EQ(sites.size(), 4U);
    std::size_t next{};
    std::size_t panels{};
    bool hasDoor{};
    for (const auto& instance : recipe->Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            if (node.Key.Node == scene::NodeId{.Low = 0x1003})
            {
                ASSERT_EQ(node.Components.size(), 2U);
                const auto door =
                    std::ranges::find(node.Components, scene::ComponentId{.High = 0x6f726967696e2e64, .Low = 1},
                                      &scene::ComponentRecipe::Id);
                ASSERT_NE(door, node.Components.end());
                const auto& fields = door->Fields;
                ASSERT_EQ(fields.size(), 2U);
                EXPECT_EQ(std::get<std::string>(fields.at(0).Data), "0.42");
                EXPECT_EQ(std::get<std::string>(fields.at(1).Data), "0.36");
                hasDoor = true;
            }
            if (node.Key.Node != scene::NodeId{.Low = 0x2001})
            {
                continue;
            }
            const auto& fields = node.Components.at(0).Fields;
            ASSERT_EQ(fields.size(), 2U);
            auto placement = instance.Placement;
            placement.append_range(node.Key.Placements);
            ASSERT_EQ(placement.size(), 1U);
            const bool left = placement.front() == scene::PlacementId{.Low = 0x1010};
            EXPECT_EQ(placement.front(), (scene::PlacementId{.Low = panels == 0 ? 0x1010U : 0x1020U}));
            ++panels;
            for (const auto& field : fields)
            {
                const auto* token = std::get_if<scene::ResourceKey>(&field.Data);
                ASSERT_NE(token, nullptr);
                EXPECT_EQ(token->Value, std::to_string(next));
                const auto& site = sites.at(next++);
                const auto* material = left ? "Materials/brick.material" : "Materials/tile.material";
                const auto* path = field.Id.Low == 1 ? "Meshes/wall.gltf" : material;
                EXPECT_EQ(site.at(0), plan.Ids.at(path));
                EXPECT_EQ(site.at(1), 0);
                EXPECT_EQ(site.at(3), asset_tools::ReferenceLoad::kSoft);
                EXPECT_EQ(site.at(4), asset_tools::ReferenceLocation::kLocal);
                EXPECT_EQ(site.at(5), asset_tools::ReferenceScope::kRuntime);
            }
        }
    }
    EXPECT_EQ(panels, 2U);
    EXPECT_TRUE(hasDoor);
}

void CheckWall(const deployment::DeploymentView& view, const MigrationPlan& plan)
{
    const deployment::ProductKey wall{.Asset = plan.Ids.at("Meshes/wall.gltf")};
    ASSERT_TRUE(view.Index.VirtualKeys.contains("/game/meshes/wall.gltf"));
    ASSERT_EQ(view.Index.VirtualKeys.at("/game/meshes/wall.gltf"), wall);
    const auto bytes = deployment::ReadBlock(view, {.Owner = wall});
    ASSERT_TRUE(bytes);
    // GeometryTF v1.63 文件头后为长度和 Geometry，布局字的高 22 位是实际绘制数。
    constexpr std::size_t kLayoutOffset = 10 + 4 + 196;
    std::uint32_t layout{};
    ASSERT_GE(bytes->size(), kLayoutOffset + sizeof(layout));
    std::memcpy(&layout, std::span(*bytes).subspan(kLayoutOffset).data(), sizeof(layout));
    EXPECT_EQ(layout >> 10U, 3U);
}

TEST(OriginMigrationCook, Incremental)
{
    MigrationFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Prepare());
    const auto& stage = fixture.Stage;
    const auto assets = stage / "Assets";
    const auto cook = [&](CookReport& report)
    { return RunStageRequest(fixture.Request, migration::GenerateId(), {}, &report); };
    CookReport cold;
    const auto first = cook(cold);
    ASSERT_TRUE(first) << Explain(first.error());
    ASSERT_EQ(cold.ConverterStarts, 4U);
    CookReport warm;
    ASSERT_TRUE(cook(warm));
    EXPECT_TRUE(warm.Encoded.empty());
    const auto tile = assets / "Textures/tile.png";
    const auto brick = assets / "Textures/brick.png";
    // 原图为单个未压缩块。修改第一个像素的红通道，并替换对应的 Adler-32 和 IDAT CRC。
    auto png = ReadCookFile(tile);
    ASSERT_EQ(png.size(), 1108U);
    ASSERT_EQ(png.at(49), 30);
    png.at(49) = static_cast<char>(0xe0);
    png.replace(1088, 8, "\xc2\xdf\x76\xe1\xd0\xe0\x09\xf5");
    WriteAssetFixture(tile, png);
    CookReport pixel;
    const auto edited = cook(pixel);
    ASSERT_TRUE(edited) << Explain(edited.error());
    EXPECT_EQ(pixel.ConverterStarts, 1U);
    const std::set<CookTaskId> tileOnly{{.SourceKey = "/Game/textures/tile.png", .Generator = "builtin.texture"}};
    EXPECT_EQ(pixel.Encoded, tileOnly);
    const auto buffer = assets / "Meshes/wall-data.bin";
    auto bytes = ReadCookFile(buffer);
    bytes.at(2) = static_cast<char>(static_cast<unsigned char>(bytes.at(2)) ^ 0x20U);
    WriteAssetFixture(buffer, bytes);
    CookReport geometry;
    const auto changed = cook(geometry);
    ASSERT_TRUE(changed) << Explain(changed.error());
    const std::set<CookTaskId> meshes{
        {.SourceKey = "/Game/meshes/wall.gltf", .Generator = "builtin.mesh"},
        {.SourceKey = "/Game/meshes/right-panel.gltf", .Generator = "builtin.mesh"},
    };
    EXPECT_EQ(geometry.Encoded, meshes);
    EXPECT_EQ(geometry.ConverterStarts, 2U);

    AssetTree original;
    CaptureAssetTree(stage, original);
    const auto moved = assets / "Textures/moved.png";
    const auto meta = assets / "Textures/moved.png.meta";
    std::error_code error;
    fs::rename(brick, moved, error);
    ASSERT_FALSE(error);
    fs::rename(assets / "Textures/brick.png.meta", meta, error);
    ASSERT_FALSE(error);
    WriteAssetFixture(assets / "Textures/spare.png", ReadCookFile(moved));
    WriteAssetFixture(assets / "Textures/spare.png.meta", asset_tools::test::kOriginTileMeta);
    CookReport relocated;
    const auto result = cook(relocated);
    ASSERT_TRUE(result) << Explain(result.error());
    const auto batch = OpenBatch(*result, result->Identity, result->Batch);
    ASSERT_TRUE(batch) << Explain(batch.error());
    const auto& index = batch->Deployment.Index;
    EXPECT_EQ(index.Products.size(), 8U);
    EXPECT_FALSE(index.VirtualKeys.contains("/game/textures/spare.png"));
    ASSERT_TRUE(index.VirtualKeys.contains("/game/textures/moved.png"));
    EXPECT_EQ(index.VirtualKeys.at("/game/textures/moved.png").Asset, fixture.Plan.Ids.at("Textures/brick.png"));
    for (const auto* key : {
             "Project.toml",
             "Assets/Scenes/origin.scene",
             "Assets/Prefabs/panel.prefab",
             "Assets/Materials/tile.material",
             "Assets/Materials/brick.material",
         })
    {
        EXPECT_EQ(ReadCookFile(stage / key), original.at(key));
    }
    const auto invalid = [&](const std::string& name, AssetIssueCategory category)
    {
        auto policy = fixture.Policy;
        policy.at("buildRoot") = name;
        policy.at("workRoot") = name + "/Stage";
        WriteAssetFixture(fixture.Request, policy.dump());
        AssetTree before;
        CaptureAssetTree(stage, before);
        const auto failure = ValidateMigration(stage, fixture.Request);
        ASSERT_FALSE(failure) << name;
        if (category == AssetIssueCategory::kUnresolvedReference)
        {
            EXPECT_TRUE(failure.error().contains("1020") && failure.error().contains("2001")) << failure.error();
        }
        else
        {
            // 引用失败可能先定位到材质。在独立冷扫描中核对伴随文件本身的精确诊断。
            const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = assets, .Owner = "game"}};
            const auto scan = AssetRegistry{}.Refresh({.Mounts = mounts});
            EXPECT_TRUE(std::ranges::any_of(scan.Issues, [&](const AssetIssue& issue)
                                            { return issue.Category == category && issue.Key.contains("moved.png"); }))
                << name << failure.error();
        }
        AssetTree after;
        CaptureAssetTree(stage, after);
        EXPECT_EQ(before, after);
    };
    const auto valid = ReadCookFile(meta);
    ASSERT_TRUE(fs::remove(meta, error));
    invalid("Missing", AssetIssueCategory::kMissingSidecar);
    WriteAssetFixture(meta, "{bad");
    invalid("Broken", AssetIssueCategory::kInvalidDocument);
    WriteAssetFixture(meta, ReadCookFile(assets / "Textures/tile.png.meta"));
    invalid("Duplicate", AssetIssueCategory::kDuplicateIdentity);
    WriteAssetFixture(meta, valid);
    ASSERT_TRUE(fs::remove(assets / "Materials/tile.material", error));
    invalid("Material", AssetIssueCategory::kUnresolvedReference);
    EXPECT_TRUE(VerifyPreparedBatch(*batch));
}

TEST(OriginMigrationCook, RealDoor)
{
    const fs::path engine{PANGU_FORGE_FIXTURE_ROOT};
    std::error_code error;
    const auto base = fs::current_path(error);
    ASSERT_FALSE(error);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto workspace = pg::test::CreateTestWorkspace(base, "Forge-" + std::to_string(stamp));
    ASSERT_TRUE(workspace) << workspace.error().message();
    const auto& root = *workspace;
    const auto source = root / "Legacy";
    fs::create_directories(source, error);
    ASSERT_FALSE(error);
    for (const auto* key : {"Project.toml", "Assets", "Source", "Shaders", "Tests", "CMakeLists.txt"})
    {
        fs::copy(engine / "Projects/OriginGame" / key, source / key, fs::copy_options::recursive, error);
        ASSERT_FALSE(error) << key << error.message();
    }
    fs::copy_file(source / "Assets/Textures/tile.png", source / "Assets/Textures/extra.png", error);
    ASSERT_FALSE(error);
    const auto inspected = InspectMigration(source / "Project.toml");
    ASSERT_TRUE(inspected) << inspected.error();
    const auto exported = ExportMigration(*inspected, root);
    ASSERT_TRUE(exported) << exported.error();
    const auto plan = LoadMigration(source / "Project.toml", root / "Migration/plan.json");
    ASSERT_TRUE(plan) << plan.error();
    const auto stage = root / "Game";
    const auto staged = StageMigration(*plan, stage);
    ASSERT_TRUE(staged) << staged.error();
    const auto gltf = Json::parse(ReadCookFile(stage / "Assets/Meshes/wall.gltf"), nullptr, false);
    ASSERT_TRUE(gltf.is_object());
    EXPECT_EQ(gltf.at("meshes").size(), 2U);
    auto request = Json::parse(ReadCookFile(stage / "AssetStage.json"), nullptr, false);
    ASSERT_TRUE(request.is_object());
    request.emplace("projectId", plan->Ids.at("Project.toml"));
    request.emplace("projectRoot", "Game");
    request.at("mounts").at(0).at("physicalRoot") = "Game/Assets";
    request.emplace("engineRoot", "Engine");
    fs::create_directory(root / "Engine", error);
    ASSERT_FALSE(error);
    request.emplace("target", "Windows");
    request.emplace("targetId", Json{{"platform", "Windows"}, {"architecture", "AMD64"}, {"configuration", "Debug"}});
    request.emplace("layout", "bundle");
    const auto patch = engine / "Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch";
    request.emplace("tools", Json{
                                 {"assetTool", PANGU_RENDER_ASSET_TOOL},
                                 {"converter", PANGU_FORGE_CONVERTER},
                                 {"patch", plugin::PathToUtf8(patch, true)},
                             });
    request.emplace("supportFiles", Json::array());
    const auto path = root / "request.json";
    const auto configure = [&](const std::string& build)
    {
        request.update(
            Json{{"buildRoot", build}, {"workRoot", build + "/Stage"}, {"destination", build + "/Delivery"}});
        WriteAssetFixture(path, request.dump());
    };
    configure("Build");
    EXPECT_FALSE(ValidateMigration(source, path));
    const auto project = stage / "Project.toml";
    const auto manifest = ReadCookFile(project);
    WriteAssetFixture(project, ReplaceFixtureValue(manifest, "[assets]", "[assets]\nmeshes = []"));
    const auto mixed = ValidateMigration(stage, path);
    ASSERT_FALSE(mixed);
    EXPECT_TRUE(mixed.error().contains("assets.meshes")) << mixed.error();
    WriteAssetFixture(project, manifest);
    const auto valid = ValidateMigration(stage, path);
    ASSERT_TRUE(valid) << valid.error();
    const auto repeated = ValidateMigration(stage, path);
    EXPECT_TRUE(repeated) << repeated.error();
    const auto schemaPath = stage / "Assets/Scenes/origin.schema.json";
    const auto schema = ReadCookFile(schemaPath);
    WriteAssetFixture(schemaPath, ReplaceFixtureValue(schema, "6f726967696e2e640000000000000002",
                                                      "6f726967696e2e640000000000000005"));
    const auto staleSchema = ValidateMigration(stage, path);
    ASSERT_FALSE(staleSchema);
    EXPECT_TRUE(staleSchema.error().contains("6f726967696e2e640000000000000001")) << staleSchema.error();
    WriteAssetFixture(schemaPath, schema);
    auto redirected = request;
    redirected.at("destination") = "Legacy/Assets/Delivery";
    WriteAssetFixture(path, redirected.dump());
    EXPECT_FALSE(ValidateMigration(stage, path));
    EXPECT_FALSE(fs::exists(source / "Assets/Delivery", error));
    EXPECT_FALSE(error);
    auto nested = request;
    nested.at("projectRoot") = plugin::PathToUtf8(stage, true);
    nested.at("mounts").at(0).at("physicalRoot") = plugin::PathToUtf8(stage / "Assets", true);
    nested.at("engineRoot") = plugin::PathToUtf8(root / "Engine", true);
    nested.at("destination") = "Delivery";
    const auto forbidden = source / "Assets/verify";
    WriteAssetFixture(forbidden / "request.json", nested.dump());
    EXPECT_FALSE(ValidateMigration(stage, forbidden / "request.json"));
    EXPECT_FALSE(fs::exists(forbidden / "Build", error));
    EXPECT_FALSE(error);
    EXPECT_FALSE(fs::exists(forbidden / "Delivery", error));
    EXPECT_FALSE(error);
    const auto permitted = source / "Build/verify";
    WriteAssetFixture(permitted / "request.json", nested.dump());
    const auto built = ValidateMigration(stage, permitted / "request.json");
    ASSERT_TRUE(built) << built.error();
    Json catalogs = Json::array();
    for (const auto* build : {"Cold", "Clean"})
    {
        configure(build);
        CookReport report;
        constexpr auto kBatch = "00000000000000000000000000000001";
        const auto receipt = RunStageRequest(path, kBatch, {}, &report);
        ASSERT_TRUE(receipt) << Explain(receipt.error());
        EXPECT_EQ(std::ranges::count(report.Encoded, "builtin.mesh", &CookTaskId::Generator), 2);
        EXPECT_EQ(std::ranges::count(report.Encoded, "builtin.texture", &CookTaskId::Generator), 2);
        EXPECT_EQ(report.ConverterStarts, 4U);
        const auto batch = OpenBatch(*receipt, receipt->Identity, kBatch);
        ASSERT_TRUE(batch) << Explain(batch.error());
        const auto& view = batch->Deployment;
        ASSERT_EQ(view.Index.Products.size(), 8U);
        EXPECT_FALSE(view.Index.Products.contains({.Asset = plan->Ids.at("Prefabs/panel.prefab")}));
        EXPECT_FALSE(view.Index.Products.contains({.Asset = plan->Ids.at("Textures/extra.png")}));
        for (const auto& [file, key] : std::map<std::string, std::string>{
                 {"Meshes/right-panel.gltf", "/game/meshes/right-panel.gltf"},
                 {"Textures/brick.png", "/game/textures/brick.png"},
                 {"Textures/tile.png", "/game/textures/tile.png"},
             })
        {
            ASSERT_TRUE(view.Index.VirtualKeys.contains(key)) << key;
            EXPECT_EQ(view.Index.VirtualKeys.at(key).Asset, plan->Ids.at(file));
        }
        ASSERT_EQ(view.Entry.Startup.InitialMappings.size(), 1U);
        EXPECT_EQ(view.Entry.Startup.InitialMappings.front().Priority, 0);
        ASSERT_EQ(view.Entry.Catalogs.size(), 1U);
        catalogs.push_back(view.Entry.Catalogs.front().Sha256);
        ASSERT_NO_FATAL_FAILURE(CheckScene(view, *plan));
        ASSERT_NO_FATAL_FAILURE(CheckWall(view, *plan));
    }
    EXPECT_EQ(catalogs.at(0), catalogs.at(1));
    const auto sceneFile = stage / "Assets/Scenes/origin.scene";
    auto scene = Json::parse(ReadCookFile(sceneFile), nullptr, false);
    scene.at("nodes").at(2).at("components").at(1).at("fields").at(0).at("value").at("type") =
        "70672e7363656e650000000000000002";
    WriteAssetFixture(sceneFile, scene.dump());
    const auto invalid = ValidateMigration(stage, path);
    ASSERT_FALSE(invalid);
    EXPECT_TRUE(invalid.error().contains("component=6f726967696e2e640000000000000001")) << invalid.error();
    EXPECT_TRUE(invalid.error().contains("field=6f726967696e2e640000000000000003")) << invalid.error();
}
} // namespace
} // namespace pg::build::test
