#include "AssetAnalysis.h"
#include "AssetFixture.h"
#include "AssetRegistryFixture.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetScan.h>
#include <InputEvent.h>
#include <InputMapping.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::asset_tools::test
{
namespace
{
constexpr std::string_view kSceneDocument = R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000",
    "nodes":[{"id":"00000000000000000000000000000001","name":"Wall","parent":null,"components":[
    {"id":"70672e7363656e650000000000000002","fields":[
    {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000004000\",\"subId\":3,\"load\":\"Soft\"}","reference":null}},
    {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006000\"}","reference":null}}]},
    {"id":"000000000000000000000000000000aa","fields":[
    {"id":"00000000000000000000000000000001","value":{"type":"000000000000000000000000000000aa",
    "json":"\"00000000000000000000000000004000\"","reference":null}}]}]}],
    "placements":[{"id":"0000000000000000000000000000000a","asset":"00000000000000000000000000002000",
    "kind":"prefab","parent":null}],"overrides":[{"top":"0000000000000000000000000000000a",
    "object":{"placements":["0000000000000000000000000000000b"],"node":"00000000000000000000000000000001"},
    "component":"70672e7363656e650000000000000002","field":"00000000000000000000000000000001",
    "original":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000004000\",\"subId\":3}","reference":null}}]})";

constexpr std::string_view kPrefabDocument =
    R"({"version":2,"kind":"prefab","asset":"00000000000000000000000000002000",
    "nodes":[],"placements":[],"overrides":[]})";
constexpr std::string_view kMaterial = R"({"version":1,"asset":"00000000000000000000000000006000",
    "baseColorTexture":"00000000000000000000000000005000"})";
constexpr std::string_view kMeshMeta = R"({"version":1,"asset":"00000000000000000000000000004000",
    "importer":"StaticMesh","settings":{}})";
constexpr std::string_view kTextureMeta = R"({"version":1,"asset":"00000000000000000000000000005000",
    "tags":["Environment.Building","Surface.Brick"],"importer":"BaseColorTexture",
    "preset":"00000000000000000000000000007001","settings":{"maxSize":8192}})";
constexpr std::string_view kSparseMeta = R"({"version":1,"asset":"00000000000000000000000000004000",
    "importer":"FixtureMesh","settings":{},"nextSubId":4,"products":[
    {"subId":1,"kind":"Mesh","sourceKey":"part-a"},{"subId":3,"kind":"Mesh","sourceKey":"part-b"}]})";

[[nodiscard]] bool HasIssueAt(const SourceAnalysis& result, std::string_view location)
{
    return std::ranges::any_of(result.Issues,
                               [location](const AssetIssue& issue) { return issue.Location == location; });
}

TEST_F(AssetAnalysis, NativeVersions)
{
    Write("World.scene", kSceneDocument);
    Write("Room.prefab", kPrefabDocument);
    Write("Controls.input", kInputDocument);
    Write("Brick.material", kMaterial);
    Write("Textures.importpreset", kPreset);

    auto schema = scene::BuiltinSceneSchema();
    const scene::ComponentId custom{.Low = 0xaa};
    schema[custom].emplace(scene::FieldId{.Low = 1},
                           scene::FieldDescription{.Type = {.Low = 0xaa}, .TargetComponent = {}});
    const input::MappingId mappingId{.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}};
    const std::array initial{input::MappingActivation{.Id = mappingId, .Priority = 0}};
    const AnalysisContext context{.SceneSchema = &schema, .InitialMappings = initial, .Target = "Android"};
    const auto world = Analyze("/Game/world.scene", context);
    EXPECT_EQ(world.Id.Low, 0x1000U);
    EXPECT_EQ(world.Version, 2U);
    EXPECT_TRUE(world.Issues.empty());
    EXPECT_EQ(world.Products, (std::vector<ProductDeclaration>{
                                  {.Id = {.Asset = {.Low = 0x1000}}, .Kind = AssetKind::kScene, .SourceKey = {}}}));
    ASSERT_EQ(world.References.size(), 4U);
    const auto mesh =
        std::ranges::find(world.References, "/nodes/0/components/0/fields/0/value/json", &ReferenceSite::Location);
    ASSERT_NE(mesh, world.References.end());
    EXPECT_EQ(mesh->ExpectedKind, AssetKind::kMesh);
    EXPECT_EQ(mesh->Target, (ProductId{.Asset = {.Low = 0x4000}, .SubId = 3}));
    EXPECT_EQ(mesh->Policy.Load, ReferenceLoad::kSoft);
    EXPECT_EQ(mesh->Overrides.Load, ReferenceLoad::kSoft);
    const auto material =
        std::ranges::find(world.References, "/nodes/0/components/0/fields/1/value/json", &ReferenceSite::Location);
    ASSERT_NE(material, world.References.end());
    EXPECT_EQ(material->Target, (ProductId{.Asset = {.Low = 0x6000}, .SubId = 0}));
    EXPECT_EQ(material->Policy.Load, ReferenceLoad::kSoft);
    EXPECT_FALSE(material->Overrides.Load);
    const auto placement = std::ranges::find(world.References, "/placements/0/asset", &ReferenceSite::Location);
    ASSERT_NE(placement, world.References.end());
    EXPECT_EQ(placement->TargetKind, ReferenceTargetKind::kSource);
    EXPECT_EQ(placement->ExpectedKind, AssetKind::kPrefab);
    EXPECT_EQ(placement->Field.Object.Placements, (std::vector<scene::PlacementId>{{.Low = 0xa}}));
    const auto overrideSite =
        std::ranges::find(world.References, "/overrides/0/original/json", &ReferenceSite::Location);
    ASSERT_NE(overrideSite, world.References.end());
    EXPECT_EQ(overrideSite->Field.Object.Placements, (std::vector<scene::PlacementId>{{.Low = 0xa}, {.Low = 0xb}}));
    EXPECT_EQ(overrideSite->Policy.Load, ReferenceLoad::kSoft);
    EXPECT_FALSE(overrideSite->Overrides.Load);

    const auto prefab = Analyze("/Game/room.prefab", context);
    EXPECT_EQ(prefab.Kind, AssetKind::kPrefab);
    EXPECT_TRUE(prefab.Products.empty());
    EXPECT_TRUE(prefab.Issues.empty());
    const auto mapping = Analyze("/Game/controls.input", context);
    EXPECT_EQ(mapping.Id.Low, 0x3000U);
    EXPECT_EQ(mapping.InitialMappingPriority, 0);
    EXPECT_EQ(mapping.Products,
              (std::vector<ProductDeclaration>{
                  {.Id = {.Asset = {.Low = 0x3000}}, .Kind = AssetKind::kInputMapping, .SourceKey = {}}}));
    const auto decoded = mapping.Mapping.value_or(input::MappingContext{});
    EXPECT_EQ(decoded.Id, mappingId);
    EXPECT_TRUE(decoded.Block);
    ASSERT_EQ(decoded.Bindings.size(), 1U);
    EXPECT_EQ(decoded.Bindings.front().Action.Key, "Gameplay.Jump");
    EXPECT_EQ(decoded.Bindings.front().Control, input::BindingControl{input::PhysicalKey::kW});
    EXPECT_FALSE(decoded.Bindings.front().Consume);
    const auto brick = Analyze("/Game/brick.material", context);
    EXPECT_TRUE(brick.Issues.empty());
    EXPECT_EQ(brick.Products, (std::vector<ProductDeclaration>{
                                  {.Id = {.Asset = {.Low = 0x6000}}, .Kind = AssetKind::kMaterial, .SourceKey = {}}}));
    ASSERT_EQ(brick.References.size(), 1U);
    EXPECT_EQ(brick.References.front().ExpectedKind, AssetKind::kTexture);
    EXPECT_EQ(brick.References.front().Policy.Load, ReferenceLoad::kHard);
    EXPECT_EQ(brick.References.front().Target, (ProductId{.Asset = {.Low = 0x5000}}));
    Write(
        "Brick.material",
        ReplaceFixtureValue(
            kMaterial, R"("baseColorTexture":"00000000000000000000000000005000")",
            R"("baseColorTexture":{"asset":"00000000000000000000000000005000","subId":0,"load":"Soft","location":"External","scope":"EditorOnly"})"));
    const auto explicitMain = Analyze("/Game/brick.material", context);
    ASSERT_EQ(explicitMain.References.size(), 1U);
    EXPECT_EQ(explicitMain.References.front().Target, brick.References.front().Target);
    EXPECT_EQ(explicitMain.References.front().Policy.Location, ReferenceLocation::kExternal);
    EXPECT_EQ(explicitMain.References.front().Overrides.Scope, ReferenceScope::kEditorOnly);
    const auto preset = Analyze("/Game/textures.importpreset", context);
    EXPECT_TRUE(preset.Issues.empty());
    EXPECT_EQ(preset.Kind, AssetKind::kImportPreset);
    EXPECT_TRUE(preset.Products.empty());

    Write("World.scene",
          ReplaceFixtureValue(kSceneDocument,
                              R"({\"asset\":\"00000000000000000000000000004000\",\"subId\":3,\"load\":\"Soft\"})",
                              R"(\"Models/wall.gltf\")"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/world.scene", context), "/nodes/0/components/0/fields/0/value/json"));
    Write("World.scene", ReplaceFixtureValue(kSceneDocument, R"("version":2)", R"("version":9)"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/world.scene", context), "/version"));
    Write("Controls.input", ReplaceFixtureValue(kInputDocument, R"("consume":false)", R"("consume":"false")"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/controls.input", context), "bindings[0].consume"));
}

TEST_F(AssetAnalysis, ExternalInputs)
{
    constexpr std::string_view kWithBuffer =
        R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Buffers/Wall.bin","byteLength":4}]})";
    Write("Meshes/Wall.gltf", kWithBuffer);
    Write("Meshes/Wall.gltf.meta", kMeshMeta);
    Write("Meshes/Buffers/Wall.bin", "data");
    Write("Brick.png", "png fixture");
    Write("Brick.png.meta", kTextureMeta);
    Write("Textures.importpreset", kPreset);

    AnalysisContext context{.Target = "Android", .MaxTextureSize = 8192};
    auto mesh = Analyze("/Game/meshes/wall.gltf", context);
    EXPECT_TRUE(mesh.Issues.empty());
    EXPECT_EQ(mesh.Products, (std::vector<ProductDeclaration>{
                                 {.Id = {.Asset = {.Low = 0x4000}}, .Kind = AssetKind::kMesh, .SourceKey = {}}}));
    const auto buffer = std::ranges::find(mesh.AuxiliaryInputs, "/buffers/0/uri", &AuxiliaryInput::Location);
    ASSERT_NE(buffer, mesh.AuxiliaryInputs.end());
    EXPECT_EQ(buffer->File.Key, "/Game/meshes/buffers/wall.bin");
    EXPECT_EQ(buffer->File.Length, 4U);

    Write("Wall Data.bin", "data");
    Write("Meshes/Wall.gltf", ReplaceFixtureValue(kWithBuffer, "Buffers/Wall.bin", "../Wall%20Data.bin"));
    const auto parentBuffer = Analyze("/Game/meshes/wall.gltf", context);
    EXPECT_TRUE(parentBuffer.Issues.empty());
    const auto parentInput =
        std::ranges::find(parentBuffer.AuxiliaryInputs, "/buffers/0/uri", &AuxiliaryInput::Location);
    ASSERT_NE(parentInput, parentBuffer.AuxiliaryInputs.end());
    EXPECT_EQ(parentInput->File.Key, "/Game/wall data.bin");
    const auto reread = ReadAssetInput(parentInput->File);
    ASSERT_TRUE(reread);
    EXPECT_EQ(*reread, "data");

    Write("Meshes/Wall.gltf",
          ReplaceFixtureValue(kWithBuffer, "Buffers/Wall.bin", "data:application/octet-stream;base64,ZGF0YQ=="));
    const auto embedded = Analyze("/Game/meshes/wall.gltf", context);
    EXPECT_TRUE(embedded.Issues.empty());
    EXPECT_EQ(embedded.AuxiliaryInputs.size(), 1U);

    const std::array presets{Analyze("/Game/textures.importpreset", context)};
    const auto presetSize = presets.front().EffectiveSettings.MaxSize.value_or(TextureSizeSetting{});
    EXPECT_EQ(presetSize.Value, 2048U);
    EXPECT_EQ(presetSize.Layer, SettingLayer::kPresetTarget);
    context.Presets = presets;
    const auto texture = Analyze("/Game/brick.png", context);
    EXPECT_TRUE(texture.Issues.empty());
    EXPECT_EQ(texture.Products, (std::vector<ProductDeclaration>{
                                    {.Id = {.Asset = {.Low = 0x5000}}, .Kind = AssetKind::kTexture, .SourceKey = {}}}));
    EXPECT_EQ(texture.Tags, (std::vector<std::string>{"Environment.Building", "Surface.Brick"}));
    const auto assetSize = texture.EffectiveSettings.MaxSize.value_or(TextureSizeSetting{});
    EXPECT_EQ(assetSize.Value, 8192U);
    EXPECT_EQ(assetSize.Layer, SettingLayer::kAsset);
    EXPECT_EQ(assetSize.Key, "/Game/brick.png.meta");
    EXPECT_EQ(assetSize.Location, "/settings/maxSize");
    Write("Brick.png.meta", ReplaceFixtureValue(kTextureMeta, R"({"maxSize":8192})", "{}"));
    const auto fromPreset = Analyze("/Game/brick.png", context);
    const auto inheritedSize = fromPreset.EffectiveSettings.MaxSize.value_or(TextureSizeSetting{});
    EXPECT_EQ(inheritedSize.Value, 2048U);
    EXPECT_EQ(inheritedSize.Key, "/Game/textures.importpreset");
    EXPECT_EQ(inheritedSize.Location, "/platforms/Android/maxSize");
    const std::array projectSettings{
        ProjectImportSettings{
            .Importer = "BaseColorTexture",
            .Settings =
                {
                    .MaxSize =
                        TextureSizeSetting{.Value = 1024, .Key = "/Game/project.toml", .Location = "/texture/maxSize"},
                },
        },
    };
    context.ProjectSettings = projectSettings;
    Write("Brick.png.meta",
          R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})");
    const auto fromProject = Analyze("/Game/brick.png", context);
    const auto projectSize = fromProject.EffectiveSettings.MaxSize.value_or(TextureSizeSetting{});
    EXPECT_EQ(projectSize.Value, 1024U);
    EXPECT_EQ(projectSize.Layer, SettingLayer::kProject);
    Write("Brick.png.meta",
          ReplaceFixtureValue(kTextureMeta, R"("settings":{"maxSize":8192})",
                              R"("settings":{"maxSize":8192},"platforms":{"Android":{"maxSize":4096}})"));
    const auto fromAssetTarget = Analyze("/Game/brick.png", context);
    const auto targetSize = fromAssetTarget.EffectiveSettings.MaxSize.value_or(TextureSizeSetting{});
    EXPECT_EQ(targetSize.Value, 4096U);
    EXPECT_EQ(targetSize.Layer, SettingLayer::kAssetTarget);

    Write("Meshes/Wall.gltf", ReplaceFixtureValue(kWithBuffer, "Buffers/Wall.bin", "https://example.invalid/wall.bin"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/meshes/wall.gltf", context), "/buffers/0/uri"));
    Write("Meshes/Wall.gltf", ReplaceFixtureValue(kWithBuffer, "Buffers/Wall.bin", "..%2F..%2Foutside.bin"));
    const auto outside = Analyze("/Game/meshes/wall.gltf", context);
    ASSERT_FALSE(outside.Issues.empty());
    EXPECT_EQ(outside.Issues.front().Category, AssetIssueCategory::kOutsideRoot);
    EXPECT_EQ(outside.Issues.front().Location, "/buffers/0/uri");
    Write("Meshes/Wall.gltf", kGltf);
    Write("Meshes/Wall.gltf.meta", ReplaceFixtureValue(kMeshMeta, "StaticMesh", "BaseColorTexture"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/meshes/wall.gltf", context), "/importer"));
    Write("Meshes/Wall.gltf.meta", "{");
    const auto broken = Analyze("/Game/meshes/wall.gltf", context);
    ASSERT_FALSE(broken.Issues.empty());
    EXPECT_EQ(broken.Issues.front().Key, "/Game/meshes/wall.gltf.meta");
    Write("Textures.importpreset",
          ReplaceFixtureValue(kPreset, R"("importer":)", R"("preset":"00000000000000000000000000007002","importer":)"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/textures.importpreset", context), "/preset"));
    Write("Textures.importpreset",
          ReplaceFixtureValue(
              kPreset,
              R"("importer":"BaseColorTexture","settings":{"maxSize":4096},"platforms":{"Android":{"maxSize":2048}})",
              R"("importer":"StaticMesh","settings":{})"));
    const std::array wrongPresets{Analyze("/Game/textures.importpreset", context)};
    context.Presets = wrongPresets;
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/brick.png", context), "/preset"));
}

TEST_F(AssetAnalysis, SparseProducts)
{
    Write("Parts.gltf", kGltf);
    Write("Parts.gltf.meta", kSparseMeta);
    const std::array importers{kFixtureMesh};
    std::array sourceKeys{
        ImportedSourceProduct{.Key = "part-a", .Kind = AssetKind::kMesh},
        ImportedSourceProduct{.Key = "part-b", .Kind = AssetKind::kMesh},
    };
    const std::array sources{ImportedSourceProducts{.File = "/Game/parts.gltf", .Products = sourceKeys}};
    const AnalysisContext context{.AdditionalImporters = importers, .ImportedProducts = sources};
    const auto original = Analyze("/Game/parts.gltf", context);
    EXPECT_TRUE(original.Issues.empty());
    EXPECT_EQ(original.NextSubId, 4U);
    const std::vector<ProductDeclaration> expected{
        {.Id = {.Asset = {.Low = 0x4000}, .SubId = 1}, .Kind = AssetKind::kMesh, .SourceKey = "part-a"},
        {.Id = {.Asset = {.Low = 0x4000}, .SubId = 3}, .Kind = AssetKind::kMesh, .SourceKey = "part-b"},
    };
    EXPECT_EQ(original.Products, expected);
    std::ranges::reverse(sourceKeys);
    Write("Parts.gltf.meta",
          ReplaceFixtureValue(
              kSparseMeta,
              R"({"subId":1,"kind":"Mesh","sourceKey":"part-a"},{"subId":3,"kind":"Mesh","sourceKey":"part-b"})",
              R"({"subId":3,"kind":"Mesh","sourceKey":"part-b"},{"subId":1,"kind":"Mesh","sourceKey":"part-a"})"));
    EXPECT_EQ(Analyze("/Game/parts.gltf", context).Products, expected);

    for (const auto* const number : {"0", "1", "-1", "3.0", "4294967296"})
    {
        SCOPED_TRACE(number);
        Write("Parts.gltf.meta", ReplaceFixtureValue(kSparseMeta, R"("subId":3)", std::string(R"("subId":)") + number));
        const auto invalid = Analyze("/Game/parts.gltf", context);
        EXPECT_TRUE(HasIssueAt(invalid, "/products/1/subId"));
        EXPECT_TRUE(invalid.Products.empty());
    }
    Write("Parts.gltf.meta", ReplaceFixtureValue(kSparseMeta, R"("kind":"Mesh")", R"("kind":"Texture")"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/parts.gltf", context), "/products/0/kind"));
    Write("Parts.gltf.meta", ReplaceFixtureValue(kSparseMeta, R"("sourceKey":"part-b")", R"("sourceKey":"part-a")"));
    EXPECT_TRUE(HasIssueAt(Analyze("/Game/parts.gltf", context), "/products/1/sourceKey"));

    Write("Parts.gltf.meta", ReplaceFixtureValue(kSparseMeta, R"("nextSubId":4)", R"("nextSubId":4294967296)"));
    const auto exhausted = Analyze("/Game/parts.gltf", context);
    EXPECT_TRUE(exhausted.Issues.empty());
    EXPECT_EQ(exhausted.NextSubId, std::uint64_t{4294967296});
    EXPECT_EQ(exhausted.Products, expected);
    for (const auto* const number : {"0", "3", "4294967297"})
    {
        Write("Parts.gltf.meta",
              ReplaceFixtureValue(kSparseMeta, R"("nextSubId":4)", std::string(R"("nextSubId":)") + number));
        EXPECT_TRUE(HasIssueAt(Analyze("/Game/parts.gltf", context), "/nextSubId"));
    }
    Write("Parts.gltf.meta", kSparseMeta);
    sourceKeys.front().Key = "part-c";
    const auto stale = Analyze("/Game/parts.gltf", context);
    EXPECT_TRUE(HasIssueAt(stale, "/products/1/sourceKey"));
    EXPECT_TRUE(stale.Products.empty());
}

TEST_F(AssetAnalysis, ResolvesAuxiliaryPathFromOpenedDirectories)
{
    Write("Wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Link/../Surface.bin","byteLength":4}]})");
    Write("Wall.gltf.meta", kMeshMeta);
    Write("Folder/Nested/keep.txt", "keep");
    Write("Folder/Surface.bin", "real");
    Write("Surface.bin", "fake");
    std::error_code error;
    fs::create_directory_symlink(WorkspaceRoot() / "Folder/Nested", WorkspaceRoot() / "Link", error);
    constexpr int kWindowsPrivilegeNotHeld = 1314;
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted ||
        error.value() == kWindowsPrivilegeNotHeld)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();
    const auto result = Analyze("/Game/wall.gltf");
    EXPECT_TRUE(result.Issues.empty());
    const auto buffer = std::ranges::find(result.AuxiliaryInputs, "/buffers/0/uri", &AuxiliaryInput::Location);
    ASSERT_NE(buffer, result.AuxiliaryInputs.end());
    EXPECT_EQ(buffer->File.Key, "/Game/folder/surface.bin");
    EXPECT_EQ(buffer->File.AccessKey, "/Game/surface.bin");
    const auto bytes = ReadAssetInput(buffer->File);
    ASSERT_TRUE(bytes);
    EXPECT_EQ(*bytes, "real");
}

TEST_F(AssetAnalysis, ChecksAuxiliaryConflictsAcrossSources)
{
    constexpr std::string_view kInput = R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Input.bin","byteLength":4}]})";
    Write("One.gltf", kInput);
    Write("One.gltf.meta", kMeshMeta);
    Write("Two.gltf", kInput);
    Write("Two.gltf.meta", ReplaceFixtureValue(kMeshMeta, "4000", "4001"));
    Write("Input.bin", "data");
    std::array shared{Analyze("/Game/one.gltf"), Analyze("/Game/two.gltf")};
    ValidateAnalysisInputs({}, shared);
    EXPECT_EQ(shared.front().Products.size(), 1U);
    EXPECT_EQ(shared.back().Products.size(), 1U);

    Write("Folder/keep.txt", "keep");
    Write("Two.gltf", ReplaceFixtureValue(kInput, "Input.bin", "Folder/../Input.bin"));
    std::array equivalent{Analyze("/Game/one.gltf"), Analyze("/Game/two.gltf")};
    ValidateAnalysisInputs({}, equivalent);
    EXPECT_EQ(equivalent.front().Products.size(), 1U);
    EXPECT_EQ(equivalent.back().Products.size(), 1U);

    std::error_code error;
    fs::create_hard_link(WorkspaceRoot() / "Input.bin", WorkspaceRoot() / "Alias.bin", error);
    ASSERT_FALSE(error) << error.message();
    Write("Two.gltf", ReplaceFixtureValue(kInput, "Input.bin", "Alias.bin"));
    std::array aliases{Analyze("/Game/one.gltf"), Analyze("/Game/two.gltf")};
    ValidateAnalysisInputs({}, aliases);
    for (const auto& analysis : aliases)
    {
        ASSERT_FALSE(analysis.Issues.empty());
        EXPECT_EQ(analysis.Issues.front().Category, AssetIssueCategory::kPhysicalAlias);
        EXPECT_EQ(analysis.Issues.front().Location, "/buffers/0/uri");
        EXPECT_TRUE(analysis.Products.empty());
    }

    Write("Brick.material", kMaterial);
    fs::create_hard_link(WorkspaceRoot() / "Brick.material", WorkspaceRoot() / "MaterialAlias.bin", error);
    ASSERT_FALSE(error) << error.message();
    Write("One.gltf", ReplaceFixtureValue(kInput, "Input.bin", "MaterialAlias.bin"));
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
    const auto scan = ScanAssets(mounts);
    std::array withScanned{Analyze("/Game/one.gltf"), Analyze("/Game/brick.material")};
    ValidateAnalysisInputs(scan.Files, withScanned);
    EXPECT_TRUE(withScanned.front().Products.empty());
    EXPECT_TRUE(withScanned.back().Products.empty());
    EXPECT_TRUE(HasIssueAt(withScanned.front(), "/buffers/0/uri"));
}

TEST_F(AssetAnalysis, RejectsAuxiliarySymbolicAlias)
{
    Write("Wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[
        {"uri":"Input.bin","byteLength":4},{"uri":"Alias.bin","byteLength":4}]})");
    Write("Wall.gltf.meta", kMeshMeta);
    Write("Input.bin", "data");
    std::error_code error;
    fs::create_symlink("Input.bin", WorkspaceRoot() / "Alias.bin", error);
    constexpr int kWindowsPrivilegeNotHeld = 1314;
    if (error == std::errc::permission_denied || error == std::errc::operation_not_permitted ||
        error.value() == kWindowsPrivilegeNotHeld)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();

    const auto result = Analyze("/Game/wall.gltf");
    EXPECT_TRUE(result.Products.empty());
    ASSERT_EQ(result.Issues.size(), 2U);
    EXPECT_EQ(result.Issues.front().Category, AssetIssueCategory::kPhysicalAlias);
    EXPECT_TRUE(HasIssueAt(result, "/buffers/0/uri"));
    EXPECT_TRUE(HasIssueAt(result, "/buffers/1/uri"));
}

TEST_F(AssetAnalysis, RejectsConflictingContentObservations)
{
    constexpr std::string_view kInput = R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Input.bin","byteLength":4}]})";
    Write("One.gltf", kInput);
    Write("One.gltf.meta", kMeshMeta);
    Write("Two.gltf", kInput);
    Write("Two.gltf.meta", ReplaceFixtureValue(kMeshMeta, "4000", "4001"));
    Write("Input.bin", "data");
    const auto first = Analyze("/Game/one.gltf");
    ASSERT_TRUE(first.Issues.empty());
    Write("Input.bin", "edit");
    const auto second = Analyze("/Game/two.gltf");
    ASSERT_TRUE(second.Issues.empty());
    ASSERT_EQ(first.AuxiliaryInputs.size(), 2U);
    ASSERT_EQ(second.AuxiliaryInputs.size(), 2U);
    const auto& firstBuffer = first.AuxiliaryInputs.back().File;
    const auto& secondBuffer = second.AuxiliaryInputs.back().File;
    ASSERT_TRUE(firstBuffer.PhysicalIdentity);
    ASSERT_EQ(firstBuffer.PhysicalIdentity, secondBuffer.PhysicalIdentity);
    EXPECT_EQ(firstBuffer.Length, secondBuffer.Length);
    EXPECT_NE(firstBuffer.Digest, secondBuffer.Digest);

    std::array crossSource{first, second};
    ValidateAnalysisInputs({}, crossSource);
    for (const auto& analysis : crossSource)
    {
        EXPECT_TRUE(analysis.Products.empty());
        ASSERT_EQ(analysis.Issues.size(), 1U);
        EXPECT_EQ(analysis.Issues.front().Category, AssetIssueCategory::kInputChanged);
        EXPECT_EQ(analysis.Issues.front().Location, "/buffers/0/uri");
    }

    auto sameSource = first;
    sameSource.AuxiliaryInputs.push_back({.File = secondBuffer, .Location = "/buffers/1/uri"});
    ValidateAnalysisInputs({}, std::span{&sameSource, 1U});
    EXPECT_TRUE(sameSource.Products.empty());
    ASSERT_EQ(sameSource.Issues.size(), 2U);
    EXPECT_EQ(std::ranges::count(sameSource.Issues, AssetIssueCategory::kInputChanged, &AssetIssue::Category), 2);
    EXPECT_TRUE(HasIssueAt(sameSource, "/buffers/0/uri"));
    EXPECT_TRUE(HasIssueAt(sameSource, "/buffers/1/uri"));
}

#ifdef __linux__
TEST_F(AssetAnalysis, RejectsAuxiliaryCanonicalKeyCollision)
{
    Write("Wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[
        {"uri":"Input.bin","byteLength":4},{"uri":"input.bin","byteLength":4}]})");
    Write("Wall.gltf.meta", kMeshMeta);
    Write("Input.bin", "DATA");
    Write("input.bin", "data");
    auto result = Analyze("/Game/wall.gltf");
    ValidateAnalysisInputs({}, std::span{&result, 1U});
    EXPECT_TRUE(result.Products.empty());
    ASSERT_EQ(result.Issues.size(), 2U);
    EXPECT_EQ(result.Issues.front().Category, AssetIssueCategory::kPathCollision);
    EXPECT_TRUE(HasIssueAt(result, "/buffers/0/uri"));
    EXPECT_TRUE(HasIssueAt(result, "/buffers/1/uri"));
}

TEST_F(AssetAnalysis, RejectsAuxiliarySymbolicKeyCollision)
{
    Write("Wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[
        {"uri":"Upper.bin","byteLength":4},{"uri":"Lower.bin","byteLength":4}]})");
    Write("Wall.gltf.meta", kMeshMeta);
    Write("Data.bin", "DATA");
    Write("data.bin", "data");
    std::error_code error;
    fs::create_symlink("Data.bin", WorkspaceRoot() / "Upper.bin", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("data.bin", WorkspaceRoot() / "Lower.bin", error);
    ASSERT_FALSE(error) << error.message();

    const auto trackingCollision = Analyze("/Game/wall.gltf");
    EXPECT_TRUE(trackingCollision.Products.empty());
    ASSERT_EQ(trackingCollision.Issues.size(), 2U);
    EXPECT_EQ(trackingCollision.Issues.front().Category, AssetIssueCategory::kPathCollision);

    Write("Other.bin", "data");
    Write("Wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[
        {"uri":"Input.bin","byteLength":4},{"uri":"input.bin","byteLength":4}]})");
    fs::create_symlink("Data.bin", WorkspaceRoot() / "Input.bin", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Other.bin", WorkspaceRoot() / "input.bin", error);
    ASSERT_FALSE(error) << error.message();

    const auto accessCollision = Analyze("/Game/wall.gltf");
    EXPECT_TRUE(accessCollision.Products.empty());
    ASSERT_EQ(accessCollision.Issues.size(), 2U);
    EXPECT_EQ(accessCollision.Issues.front().Category, AssetIssueCategory::kPathCollision);
    EXPECT_TRUE(HasIssueAt(accessCollision, "/buffers/0/uri"));
    EXPECT_TRUE(HasIssueAt(accessCollision, "/buffers/1/uri"));
}
#endif

TEST_F(AssetAnalysis, AppliesForgeBufferPathBoundary)
{
    constexpr std::size_t kForgeHostLimit = 512;
    constexpr std::string_view kInput = R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Input.bin","byteLength":4}]})";
    Write("Wall.gltf.meta", kMeshMeta);
    Write("Input.bin", "data");
    Write("IInput.bin", "data");
    const auto rootBytes = WorkspaceRoot().generic_u8string().size() + 1;
    ASSERT_LT(rootBytes + 10, kForgeHostLimit);
    const auto pathBytes = kForgeHostLimit - 1 - rootBytes;
    const auto filename = pathBytes % 2 == 0 ? std::string("IInput.bin") : std::string("Input.bin");
    std::string path;
    while (path.size() + filename.size() < pathBytes)
    {
        path += "./";
    }
    path += filename;
    ASSERT_EQ(rootBytes + path.size(), kForgeHostLimit - 1);
    Write("Wall.gltf", ReplaceFixtureValue(kInput, "Input.bin", path));
    const auto within = Analyze("/Game/wall.gltf");
    EXPECT_TRUE(within.Issues.empty());
    EXPECT_EQ(within.Products.size(), 1U);

    path.insert(path.rfind("Input"), "I");
    if (filename == "IInput.bin")
    {
        Write("IIInput.bin", "data");
    }
    Write("Wall.gltf", ReplaceFixtureValue(kInput, "Input.bin", path));
    const auto tooLong = Analyze("/Game/wall.gltf");
    EXPECT_TRUE(tooLong.Products.empty());
    EXPECT_TRUE(HasIssueAt(tooLong, "/buffers/0/uri"));
}

TEST_F(AssetAnalysis, BoundsAuthorDocumentReads)
{
    const std::string oversized(scene::kMaxSceneSourceBytes + 1, ' ');
    Write("Large.scene", oversized);
    Write("Large.png", oversized);
    Write("Large.png.meta", R"({"version":1,"asset":"00000000000000000000000000005000",
        "importer":"BaseColorTexture","settings":{}})");
    const auto native = Analyze("/Game/large.scene");
    ASSERT_FALSE(native.Issues.empty());
    EXPECT_EQ(native.Issues.front().Key, "/Game/large.scene");
    EXPECT_EQ(native.Issues.front().Location, "Large.scene");
    EXPECT_EQ(Analyze("/Game/large.png").Products.size(), 1U);

    Write("Large.png.meta", oversized);
    const auto sidecar = Analyze("/Game/large.png");
    ASSERT_FALSE(sidecar.Issues.empty());
    EXPECT_EQ(sidecar.Issues.front().Key, "/Game/large.png.meta");
    EXPECT_EQ(sidecar.Issues.front().Location, "Large.png.meta");

    Write("Grows.scene", "{}");
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
    const auto scan = ScanAssets(mounts);
    const auto grows = std::ranges::find(scan.Files, "/Game/grows.scene", &FileRecord::Key);
    ASSERT_NE(grows, scan.Files.end());
    Write("Grows.scene", "{      }");
    const auto limited = ReadAssetInput(*grows, 4);
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error().Category, AssetIssueCategory::kInputChanged);
}

TEST_F(AssetAnalysis, RequiresCurrentPresetObservation)
{
    Write("Brick.png", "texture");
    Write("Brick.png.meta", kTextureMeta);
    Write("Textures.importpreset", kPreset);
    AnalysisContext context{.Target = "Android"};
    const std::array presets{Analyze("/Game/textures.importpreset", context)};
    context.Presets = presets;
    EXPECT_EQ(Analyze("/Game/brick.png", context).Products.size(), 1U);

    context.Target = "Windows";
    const auto wrongTarget = Analyze("/Game/brick.png", context);
    EXPECT_TRUE(HasIssueAt(wrongTarget, "/preset"));
    EXPECT_TRUE(wrongTarget.Products.empty());

    context.Target = "Android";
    Write("Textures.importpreset", ReplaceFixtureValue(kPreset, "2048", "3072"));
    const auto oldRecord = Analyze("/Game/brick.png", context);
    EXPECT_TRUE(HasIssueAt(oldRecord, "/preset"));
    EXPECT_TRUE(oldRecord.Products.empty());
}
} // namespace
} // namespace pg::asset_tools::test
