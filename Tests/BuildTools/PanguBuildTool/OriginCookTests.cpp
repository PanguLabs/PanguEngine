#include "AssetRegistryFixture.h"
#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "OriginFixture.h"
#include "PathEncoding.h"
#include "PreviewStage.h"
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
#include <utility>
#include <variant>

namespace pg::build::test
{
namespace
{

using OriginIds = std::map<std::string, std::string>;
struct OriginCookFixture
{
    fs::path Stage;
    fs::path Request;
    OriginIds Ids;
    Json Policy;

    void Prepare()
    {
        std::error_code error;
        const auto base = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto id = NewFixtureId();
        const auto workspace = pg::test::CreateTestWorkspace(base, id);
        ASSERT_TRUE(workspace);
        Stage = *workspace / "Game";
        Request = *workspace / "Validation/request.json";
        const fs::path engine{PANGU_FORGE_FIXTURE_ROOT};
        ASSERT_NO_FATAL_FAILURE(CopyFormalOrigin(Stage, id));
        Ids.emplace("Project.toml", id);
        for (const auto* file : {
                 "Meshes/wall.gltf.meta",
                 "Meshes/right-panel.gltf.meta",
                 "Scenes/origin.scene",
                 "Input/Gameplay.input",
                 "Textures/brick.png.meta",
                 "Textures/tile.png.meta",
                 "Materials/brick.material",
                 "Materials/tile.material",
                 "Prefabs/panel.prefab",
             })
        {
            const auto document = Json::parse(ReadCookFile(Stage / "Assets" / file), nullptr, false);
            ASSERT_TRUE(document.contains("asset")) << file;
            auto key = fs::path(file);
            if (key.extension() == ".meta")
            {
                key.replace_extension();
            }
            Ids.emplace(key.generic_string(), document.at("asset").get<std::string>());
        }
        Policy = Json::parse(ReadCookFile(Stage / "AssetStage.json"), nullptr, false);
        ASSERT_TRUE(Policy.is_object());
        Policy.emplace("projectId", id);
        Policy.emplace("projectRoot", plugin::PathToUtf8(Stage, true));
        Policy.at("mounts").at(0).at("physicalRoot") = plugin::PathToUtf8(Stage / "Assets", true);
        Policy.emplace("engineRoot", "Engine");
        fs::create_directories(Request.parent_path() / "Engine", error);
        ASSERT_FALSE(error);
        Policy.emplace("target", "Windows");
        Policy.emplace("targetId", Json{{"platform", "Windows"}, {"architecture", "x64"}, {"configuration", "Debug"}});
        Policy.emplace("layout", "bundle");
        const auto patch = engine / "Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch";
        Policy.emplace("tools", Json{
                                    {"assetTool", PANGU_RENDER_ASSET_TOOL},
                                    {"converter", PANGU_FORGE_CONVERTER},
                                    {"patch", plugin::PathToUtf8(patch, true)},
                                });
        Policy.emplace("supportFiles", Json::array());
        Policy.emplace("buildRoot", "Build");
        Policy.emplace("workRoot", "Build/Stage");
        Policy.emplace("destination", "Delivery");
        WriteAssetFixture(Request, Policy.dump());
    }
};

void CheckScene(const deployment::DeploymentView& view, const OriginIds& ids)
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
                EXPECT_EQ(site.at(0), ids.at(path));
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

void CheckWall(const deployment::DeploymentView& view, const OriginIds& ids)
{
    const deployment::ProductKey wall{.Asset = ids.at("Meshes/wall.gltf")};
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

void EditTilePixel(const fs::path& tile)
{
    // 原图为单个未压缩块。修改第一个像素的红通道，并替换对应的 Adler-32 和 IDAT CRC。
    auto png = ReadCookFile(tile);
    ASSERT_EQ(png.size(), 1108U);
    ASSERT_EQ(png.at(49), 30);
    png.at(49) = static_cast<char>(0xe0);
    png.replace(1088, 8, "\xc2\xdf\x76\xe1\xd0\xe0\x09\xf5");
    WriteAssetFixture(tile, png);
}

TEST(OriginCook, PreviewDelta)
{
    OriginCookFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Prepare());
    const auto assets = fixture.Stage / "Assets";
    const fs::path build{PANGU_PREVIEW_TEST_ROOT};
    std::error_code error;
    const auto& ids = fixture.Ids;
    const auto& tile = ids.at("Textures/tile.png");
    auto policy = fixture.Policy;
    policy.at("strategy") = "development";
    policy.at("target") = kPreviewPlatform;
    policy.at("targetId") =
        Json{{"platform", kPreviewPlatform}, {"architecture", kPreviewArchitecture}, {"configuration", "Debug"}};
    policy.at("buildRoot") = plugin::PathToUtf8(build, true);
    using Hashes = std::map<std::string, std::string>;
    Hashes hashes;
    const auto cook = [&](const std::set<std::string>& rebuilt, bool valid = true)
    {
        const auto batch = NewFixtureId();
        const auto workspace =
            build / "EditorPreview" / ids.at("Project.toml") / (PreviewHostTarget() + "-debug") / batch;
        policy.at("workRoot") = plugin::PathToUtf8(workspace / "Stage", true);
        policy.at("destination") = plugin::PathToUtf8(workspace / "Delivery", true);
        WriteAssetFixture(fixture.Request, policy.dump());
        const auto file = plugin::PathToUtf8(fixture.Request, true);
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        const auto result = RunPreviewStage(std::array<std::string_view, 4>{"--request", file, "--batch", batch});
        const auto output = testing::internal::GetCapturedStdout();
        const auto errors = testing::internal::GetCapturedStderr();
        ASSERT_EQ(result == 0, valid) << errors;
        if (!valid)
        {
            EXPECT_TRUE(output.empty());
            EXPECT_FALSE(errors.empty());
            return;
        }
        const auto receipt = Json::parse(output, nullptr, false);
        ASSERT_TRUE(receipt.is_object());
        ASSERT_EQ(receipt.at("products").size(), 8U);
        Hashes current;
        std::set<std::string> actual;
        std::set<std::string> changed;
        for (const auto& row : receipt.at("products"))
        {
            const auto asset = row.at("asset").get<std::string>();
            EXPECT_EQ(row.at("subId"), 0U);
            const auto hash = row.at("inputHash").get<std::string>();
            EXPECT_EQ(hash.size(), 64U);
            ASSERT_TRUE(current.emplace(asset, hash).second);
            if (!hashes.contains(asset) || hashes.at(asset) != hash)
            {
                changed.insert(asset);
            }
            if (row.at("rebuilt").get<bool>())
            {
                actual.insert(asset);
            }
        }
        EXPECT_EQ(actual, rebuilt);
        EXPECT_EQ(changed, rebuilt);
        hashes = std::move(current);
    };
    const std::set<std::string> meshes{ids.at("Meshes/wall.gltf"), ids.at("Meshes/right-panel.gltf")};
    auto all = meshes;
    for (const auto* key : {
             "Scenes/origin.scene",
             "Input/Gameplay.input",
             "Textures/brick.png",
             "Textures/tile.png",
             "Materials/brick.material",
             "Materials/tile.material",
         })
    {
        all.insert(ids.at(key));
    }
    ASSERT_NO_FATAL_FAILURE(cook(all));
    ASSERT_NO_FATAL_FAILURE(cook({}));
    const auto meta = assets / "Textures/tile.png.meta";
    auto settings = Json::parse(ReadCookFile(meta), nullptr, false);
    ASSERT_TRUE(settings.is_object());
    constexpr std::string_view kPreset = "00000000000000000000000000007001";
    settings.emplace("preset", kPreset);
    WriteAssetFixture(meta, settings.dump());
    const auto preset = assets / "Textures.importpreset";
    Json options{
        {"version", 1},
        {"asset", kPreset},
        {"importer", "BaseColorTexture"},
        {"settings", {{"maxSize", 1024}}},
    };
    WriteAssetFixture(preset, options.dump());
    ASSERT_NO_FATAL_FAILURE(cook({tile}));
    options.at("settings").at("maxSize") = 512;
    WriteAssetFixture(preset, options.dump());
    ASSERT_NO_FATAL_FAILURE(cook({tile}));
    ASSERT_NO_FATAL_FAILURE(EditTilePixel(assets / "Textures/tile.png"));
    ASSERT_NO_FATAL_FAILURE(cook({tile}));
    const auto buffer = assets / "Meshes/wall-data.bin";
    auto bytes = ReadCookFile(buffer);
    bytes.at(2) = static_cast<char>(static_cast<unsigned char>(bytes.at(2)) ^ 0x20U);
    WriteAssetFixture(buffer, bytes);
    ASSERT_NO_FATAL_FAILURE(cook(meshes));
    // 缺少伴随文件属于全局配对失败。这里保持身份完整，只破坏未选中模型的局部内容。
    WriteAssetFixture(assets / "Meshes/bad.gltf", "{bad");
    WriteAssetFixture(
        assets / "Meshes/bad.gltf.meta",
        R"({"version":1,"asset":"00000000000000000000000000007002","importer":"StaticMesh","settings":{}})");
    ASSERT_NO_FATAL_FAILURE(cook({}));
    WriteAssetFixture(assets / "Textures/duplicate.png", ReadCookFile(assets / "Textures/tile.png"));
    const auto duplicate = assets / "Textures/duplicate.png.meta";
    WriteAssetFixture(duplicate, settings.dump());
    ASSERT_NO_FATAL_FAILURE(cook({}, false));
    ASSERT_TRUE(fs::remove(duplicate, error));
    ASSERT_TRUE(fs::remove(assets / "Textures/duplicate.png", error));
    ASSERT_TRUE(fs::remove(assets / "Materials/tile.material", error));
    ASSERT_NO_FATAL_FAILURE(cook({}, false));
}

TEST(OriginCook, Incremental)
{
    OriginCookFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Prepare());
    const auto& stage = fixture.Stage;
    const auto assets = stage / "Assets";
    const auto cook = [&](CookReport& report) { return RunStageRequest(fixture.Request, NewFixtureId(), {}, &report); };
    CookReport cold;
    const auto first = cook(cold);
    ASSERT_TRUE(first) << Explain(first.error());
    ASSERT_EQ(cold.ConverterStarts, 4U);
    CookReport warm;
    ASSERT_TRUE(cook(warm));
    EXPECT_TRUE(warm.Encoded.empty());
    const auto tile = assets / "Textures/tile.png";
    const auto brick = assets / "Textures/brick.png";
    ASSERT_NO_FATAL_FAILURE(EditTilePixel(tile));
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
    EXPECT_EQ(index.VirtualKeys.at("/game/textures/moved.png").Asset, fixture.Ids.at("Textures/brick.png"));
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
        const auto failure = RunStageRequest(fixture.Request, NewFixtureId());
        ASSERT_FALSE(failure) << name;
        if (category == AssetIssueCategory::kUnresolvedReference)
        {
            EXPECT_TRUE(Explain(failure.error()).contains("1020") && Explain(failure.error()).contains("2001"))
                << Explain(failure.error());
        }
        else
        {
            // 引用失败可能先定位到材质。在独立冷扫描中核对伴随文件本身的精确诊断。
            const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = assets, .Owner = "game"}};
            const auto scan = AssetRegistry{}.Refresh({.Mounts = mounts});
            EXPECT_TRUE(std::ranges::any_of(scan.Issues, [&](const AssetIssue& issue)
                                            { return issue.Category == category && issue.Key.contains("moved.png"); }))
                << name << Explain(failure.error());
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

TEST(OriginCook, RealDoor)
{
    OriginCookFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Prepare());
    const auto& stage = fixture.Stage;
    const auto& path = fixture.Request;
    auto request = fixture.Policy;
    const auto gltf = Json::parse(ReadCookFile(stage / "Assets/Meshes/wall.gltf"), nullptr, false);
    ASSERT_TRUE(gltf.is_object());
    EXPECT_EQ(gltf.at("meshes").size(), 2U);
    const auto configure = [&](const std::string& build)
    {
        request.update(
            Json{{"buildRoot", build}, {"workRoot", build + "/Stage"}, {"destination", build + "/Delivery"}});
        WriteAssetFixture(path, request.dump());
    };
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
        EXPECT_FALSE(view.Index.Products.contains({.Asset = fixture.Ids.at("Prefabs/panel.prefab")}));
        for (const auto& [file, key] : std::map<std::string, std::string>{
                 {"Meshes/right-panel.gltf", "/game/meshes/right-panel.gltf"},
                 {"Textures/brick.png", "/game/textures/brick.png"},
                 {"Textures/tile.png", "/game/textures/tile.png"},
             })
        {
            ASSERT_TRUE(view.Index.VirtualKeys.contains(key)) << key;
            EXPECT_EQ(view.Index.VirtualKeys.at(key).Asset, fixture.Ids.at(file));
        }
        ASSERT_EQ(view.Entry.Startup.InitialMappings.size(), 1U);
        EXPECT_EQ(view.Entry.Startup.InitialMappings.front().Priority, 0);
        ASSERT_EQ(view.Entry.Catalogs.size(), 1U);
        catalogs.push_back(view.Entry.Catalogs.front().Sha256);
        ASSERT_NO_FATAL_FAILURE(CheckScene(view, fixture.Ids));
        ASSERT_NO_FATAL_FAILURE(CheckWall(view, fixture.Ids));
    }
    EXPECT_EQ(catalogs.at(0), catalogs.at(1));
    const auto sceneFile = stage / "Assets/Scenes/origin.scene";
    auto scene = Json::parse(ReadCookFile(sceneFile), nullptr, false);
    scene.at("nodes").at(2).at("components").at(1).at("fields").at(0).at("value").at("type") =
        "70672e7363656e650000000000000002";
    WriteAssetFixture(sceneFile, scene.dump());
    const auto invalid = RunStageRequest(path, NewFixtureId());
    ASSERT_FALSE(invalid);
    EXPECT_TRUE(Explain(invalid.error()).contains("component=6f726967696e2e640000000000000001"))
        << Explain(invalid.error());
    EXPECT_TRUE(Explain(invalid.error()).contains("field=6f726967696e2e640000000000000003"))
        << Explain(invalid.error());
}
} // namespace
} // namespace pg::build::test
