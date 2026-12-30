#include "AssetMigration.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include "BuiltinCookFixture.h"
#include "MigrationDocuments.h"
#include "PathEncoding.h"

#include <AssetIdentity.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::build::test
{
namespace
{
class AssetMigration : public asset_tools::test::AssetWorkspace
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const fs::path source{PANGU_MIGRATION_ORIGIN};
        std::error_code error;
        fs::create_directory(Root(), error);
        ASSERT_FALSE(error);
        for (const auto* item : {"Project.toml", "Assets", "Source", "Shaders", "Tests", "CMakeLists.txt"})
        {
            fs::copy(source / item, Root() / item, fs::copy_options::recursive, error);
            ASSERT_FALSE(error) << item << error.message();
        }
    }

    [[nodiscard]] fs::path Root() const { return WorkspaceRoot() / "OriginGame"; }
    [[nodiscard]] fs::path Project() const { return Root() / "Project.toml"; }
    [[nodiscard]] fs::path Build() const { return WorkspaceRoot() / "Build"; }
};

TEST_F(AssetMigration, EffectiveFields)
{
    const auto beforeManifest = ReadCookFile(Project());
    WriteAssetFixture(Project(), "# Project header\n" + beforeManifest + "\n# Keep these notes\n");
    WriteAssetFixture(Root() / "Assets/Textures/tile.png.meta", asset_tools::test::kOriginTileMeta);
    WriteAssetFixture(
        Root() / "Assets/Materials/other.material.json",
        R"({"version":1,"asset":"00000000000000000000000000006100","baseColorTexture":"00000000000000000000000000005001"})");
    AssetTree before;
    CaptureAssetTree(Root(), before);
    const auto inspected = InspectMigration(Project());
    ASSERT_TRUE(inspected) << inspected.error();
    const auto exported = ExportMigration(*inspected, Build());
    ASSERT_TRUE(exported) << exported.error();
    const auto plan = LoadMigration(Project(), Build() / "Migration/plan.json");
    ASSERT_TRUE(plan) << plan.error();
    const auto stage = Build() / "Copy";
    const auto result = StageMigration(*plan, stage);
    ASSERT_TRUE(result) << result.error();
    const auto assets = stage / "Assets";
    const auto read = [&](const auto& file) { return Json::parse(ReadCookFile(assets / file), nullptr, false); };
    const auto scene = read("Scenes/origin.scene");
    const auto prefab = read("Prefabs/panel.prefab");
    const auto mapping = read("Input/Gameplay.input");
    ASSERT_TRUE(scene.is_object() && prefab.is_object() && mapping.is_object());
    EXPECT_EQ(scene.at("asset"), "00000000000000000000000000001000");
    EXPECT_EQ(prefab.at("asset"), "00000000000000000000000000002000");
    EXPECT_EQ(mapping.at("asset"), "00000000000000000000000000003000");
    for (const auto* doc : {&scene, &prefab, &mapping})
    {
        EXPECT_EQ(doc->at("version"), 2);
    }
    const auto legacy = [&](const auto& file)
    { return Json::parse(ReadCookFile(Root() / "Assets" / file), nullptr, false); };
    EXPECT_EQ(scene.at("nodes"), legacy("Scenes/origin.scene.json").at("nodes"));
    EXPECT_EQ(scene.at("placements"), legacy("Scenes/origin.scene.json").at("placements"));
    EXPECT_EQ(mapping.at("bindings"), legacy("Input/Gameplay.input.json").at("bindings"));
    EXPECT_EQ(mapping.at("block"), false);
    const auto& fields = prefab.at("nodes").at(0).at("components").at(0).at("fields");
    const auto& overrideRow = scene.at("overrides").at(0);
    EXPECT_EQ(overrideRow.at("top"), "00000000000000000000000000001020");
    EXPECT_EQ(overrideRow.at("object").at("node"), "00000000000000000000000000002001");
    EXPECT_EQ(overrideRow.at("field"), "00000000000000000000000000000002");
    const auto checkReference = [&](const Json& value, const char* key)
    {
        EXPECT_TRUE(value.at("reference").is_null());
        const auto ref = Json::parse(value.at("json").get_ref<const std::string&>(), nullptr, false);
        ASSERT_TRUE(ref.is_object());
        EXPECT_EQ(ref.at("asset"), plan->Ids.at(key));
        EXPECT_EQ(ref.at("subId"), 0);
    };
    checkReference(fields.at(0).at("value"), "Meshes/wall.gltf");
    checkReference(fields.at(1).at("value"), "Materials/brick.material");
    checkReference(overrideRow.at("original"), "Materials/tile.material");
    EXPECT_EQ(read("Materials/other.material"), legacy("Materials/other.material.json"));
    EXPECT_EQ(ReadCookFile(assets / "Textures/tile.png.meta"), asset_tools::test::kOriginTileMeta);
    EXPECT_EQ(ReadCookFile(assets / "Meshes/wall-data.bin"), ReadCookFile(Root() / "Assets/Meshes/wall-data.bin"));
    const auto policy = Json::parse(ReadCookFile(stage / "AssetStage.json"), nullptr, false);
    ASSERT_TRUE(policy.is_object());
    EXPECT_EQ(policy.at("initialMappings").at(0).at("priority"), 0);
    EXPECT_EQ(policy.at("initialMappings").at(0).at("id"), mapping.at("asset"));
    EXPECT_EQ(policy.at("sceneSchema"), "/Game/Scenes/origin.schema.json");
    EXPECT_EQ(policy.at("mounts").at(0).at("physicalRoot"), "Assets");
    const auto manifest = ReadCookFile(stage / "Project.toml");
    for (const auto* value :
         {"# Project header", "# Keep these notes", "OriginEditor", "Scenes/origin.schema.json", "initialMappings"})
    {
        EXPECT_TRUE(manifest.contains(value)) << value;
    }
    EXPECT_FALSE(manifest.contains("inputMappings"));
    EXPECT_FALSE(manifest.contains("meshes"));
    const auto module = ReadCookFile(stage / "Source/OriginGame/OriginGameModule.cpp");
    EXPECT_TRUE(module.contains("\"/Game/Scenes/origin.scene\""));
    EXPECT_TRUE(module.contains("retained-scene"));
    const auto tests = ReadCookFile(stage / "Tests/DoorTrajectoryTests.cpp");
    EXPECT_TRUE(tests.contains("\"/Game/Scenes/origin.scene\""));
    EXPECT_TRUE(tests.contains("assets / \"Scenes/origin.scene\""));
    EXPECT_TRUE(tests.contains("assets / \"Prefabs/panel.prefab\""));
    for (const auto& [oldName, newName] : plan->Documents)
    {
        std::error_code error;
        EXPECT_FALSE(fs::exists(assets / oldName, error));
        EXPECT_TRUE(fs::exists(assets / newName, error));
    }
    EXPECT_FALSE(StageMigration(*plan, Root() / "Assets/Copy"));
    EXPECT_FALSE(StageMigration(*plan, stage));
    auto changed = *plan;
    changed.CallSites.front().Offset++;
    EXPECT_FALSE(StageMigration(changed, Build() / "Forged"));
    AssetTree after;
    CaptureAssetTree(Root(), after);
    EXPECT_EQ(after, before);
    WriteAssetFixture(Project(), beforeManifest);
    EXPECT_FALSE(StageMigration(*plan, Build() / "Stale"));
}

TEST_F(AssetMigration, EntrypointsRequireUniqueCodeSites)
{
    const auto module = Root() / "Source/OriginGame/OriginGameModule.cpp";
    const auto tests = Root() / "Tests/DoorTrajectoryTests.cpp";
    const auto original = ReadCookFile(module);
    const auto originalTests = ReadCookFile(tests);
    const auto check = [&](const std::string& label, bool valid)
    {
        SCOPED_TRACE(label);
        const auto build = Build() / label;
        const auto inspected = InspectMigration(Project());
        ASSERT_TRUE(inspected) << inspected.error();
        const auto exported = ExportMigration(*inspected, build);
        ASSERT_TRUE(exported) << exported.error();
        const auto plan = LoadMigration(Project(), build / "Migration/plan.json");
        ASSERT_TRUE(plan) << plan.error();
        const auto stage = build / "Copy";
        const auto result = StageMigration(*plan, stage);
        if (!valid)
        {
            EXPECT_FALSE(result);
            std::error_code error;
            EXPECT_FALSE(fs::exists(stage, error));
            EXPECT_FALSE(error);
            return;
        }
        ASSERT_TRUE(result) << result.error();
        const auto code = ReadCookFile(stage / "Source/OriginGame/OriginGameModule.cpp");
        EXPECT_TRUE(code.contains("scene  == \"/Game/Scenes/origin.scene\""));
        EXPECT_TRUE(code.contains("// if (scene == \"Scenes/origin.scene.json\")"));
        EXPECT_TRUE(code.contains("/*\nif (scene == \"Scenes/origin.scene.json\")\n*/"));
        const auto testCode = ReadCookFile(stage / "Tests/DoorTrajectoryTests.cpp");
        EXPECT_TRUE(testCode.contains("game.Start(\"OriginGame\", \"/Game/Scenes/origin.scene\")"));
        EXPECT_TRUE(testCode.contains("// game.Start(\"OriginGame\", \"Scenes/origin.scene.json\")"));
    };
    const std::string comments =
        "// if (scene == \"Scenes/origin.scene.json\")\n/*\nif (scene == \"Scenes/origin.scene.json\")\n*/\n";
    const std::string testComment = "// game.Start(\"OriginGame\", \"Scenes/origin.scene.json\")\n";
    const auto altered = ReplaceFixtureValue(original, "scene == \"Scenes/origin.scene.json\"",
                                             "scene  == \"Scenes/origin.scene.json\"");
    WriteAssetFixture(module, comments + altered);
    WriteAssetFixture(tests, testComment + originalTests);
    check("Format", true);
    WriteAssetFixture(module, comments + ReplaceFixtureValue(original, "Scenes/origin.scene.json", "missing"));
    check("Missing", false);
    WriteAssetFixture(module, original + "\nif (scene == \"Scenes/origin.scene.json\") {}\n");
    check("Ambiguous", false);
    WriteAssetFixture(module, original);
    for (const auto* site : {"game.Start", "workspace.Register(kPanel", "workspace.Register(kScene"})
    {
        WriteAssetFixture(tests, testComment + ReplaceFixtureValue(originalTests, site, std::string("other_") + site));
        check(std::string(site), false);
    }
}

TEST_F(AssetMigration, Inventory)
{
    WriteAssetFixture(Root() / "Build/ignored.png", "generated");
    const auto document = Root() / "Assets/Scenes/origin.scene.json";
    WriteAssetFixture(document, ReplaceFixtureValue(ReadCookFile(document), "SlidingDoor", "Textures/extra.png"));
    AssetTree before;
    CaptureAssetTree(WorkspaceRoot(), before);
    const auto inspected = InspectMigration(Project());
    ASSERT_TRUE(inspected) << inspected.error();
    const auto& plan = *inspected;
    EXPECT_TRUE(plan.Conflicts.empty()) << testing::PrintToString(plan.Conflicts);
    EXPECT_EQ(plan.Meshes.size(), 2U);
    EXPECT_EQ(plan.Textures.size(), 2U);
    EXPECT_EQ(plan.Materials.size(), 2U);
    EXPECT_TRUE(plan.Unregistered.contains("Meshes/wall-data.bin"));
    EXPECT_TRUE(plan.UnusedRegistered.contains("Meshes/right-panel.gltf"));
    EXPECT_FALSE(plan.UnusedRegistered.contains("Meshes/wall.gltf"));
    EXPECT_EQ(plan.Fields.size(), 3U);
    EXPECT_EQ(plan.Buffers.size(), 2U);
    EXPECT_TRUE(plan.Buffers.at("Meshes/right-panel.gltf").contains("Meshes/wall-data.bin"));
    EXPECT_TRUE(plan.ExtraReasons.contains("Meshes/right-panel.gltf"));
    EXPECT_TRUE(std::ranges::any_of(plan.Fields,
                                    [](const auto& field)
                                    {
                                        return field.Pointer == "/overrides/0/original" &&
                                               field.Source == "Textures/tile.png" &&
                                               field.Target == "Materials/tile.material";
                                    }));
    EXPECT_TRUE(plan.Inputs.contains("Assets/Scenes/origin.schema.json"));
    EXPECT_FALSE(plan.Inputs.contains("Build/ignored.png"));
    for (const auto* path : {
             "Source/OriginGame/RetainedScene.cpp",
             "Source/OriginGame/OriginGameModule.cpp",
             "Tests/DoorTrajectoryTests.cpp",
             "Shaders/FSL/retained-scene.list",
         })
    {
        EXPECT_TRUE(std::ranges::any_of(plan.CallSites, [path](const auto& site) { return site.File == path; }))
            << path;
    }
    const auto project = plugin::PathToUtf8(Project());
    const std::array<std::string_view, 3> args{"inspect", "--project", project};
    testing::internal::CaptureStdout();
    const int status = RunAssetMigration(args);
    const auto inventory = Json::parse(testing::internal::GetCapturedStdout(), nullptr, false);
    ASSERT_EQ(status, 0);
    ASSERT_TRUE(inventory.is_object());
    EXPECT_EQ(inventory.at("oldIds").at("Input/Gameplay.input"), "00000000000000000000000000003000");
    EXPECT_EQ(inventory.at("fields").size(), 3U);
    AssetTree after;
    CaptureAssetTree(WorkspaceRoot(), after);
    EXPECT_EQ(after, before);
    WriteAssetFixture(Root() / "Assets/Textures/extra.png", "new");
    const auto extended = InspectMigration(Project());
    ASSERT_TRUE(extended);
    EXPECT_TRUE(extended->Unregistered.contains("Textures/extra.png"));
    EXPECT_EQ(extended->Textures.size(), 3U);
    EXPECT_EQ(extended->Materials.size(), 2U);
}

TEST_F(AssetMigration, StableExport)
{
    WriteAssetFixture(Root() / "Assets/Textures/tile.png.meta", asset_tools::test::kOriginTileMeta);
    AssetTree before;
    CaptureAssetTree(Root(), before);
    const auto plan = InspectMigration(Project());
    ASSERT_TRUE(plan) << plan.error();
    EXPECT_EQ(plan->Textures.size(), 2U);
    ASSERT_TRUE(plan->Conflicts.empty()) << testing::PrintToString(plan->Conflicts);
    const auto exported = ExportMigration(*plan, Build());
    ASSERT_TRUE(exported) << exported.error();
    const auto path = Build() / "Migration/plan.json";
    const auto bytes = ReadCookFile(path);
    const auto first = Json::parse(bytes, nullptr, false);
    ASSERT_TRUE(first.is_object());
    EXPECT_EQ(first.at("version"), 1);
    EXPECT_EQ(first.at("ids").at("Textures/tile.png"), "00000000000000000000000000005001");
    EXPECT_EQ(first.at("ids").at("Scenes/origin.scene"), "00000000000000000000000000001000");
    EXPECT_EQ(first.at("materials").at("Textures/tile.png"), "Materials/tile.material");
    EXPECT_EQ(first.at("ids").size(), 10U);
    std::set<std::string> ids;
    for (const auto& id : first.at("ids"))
    {
        ASSERT_TRUE(id.is_string());
        const auto text = id.get<std::string>();
        const auto parsed = ParseAssetId(text);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(FormatAssetId(*parsed), text);
        EXPECT_TRUE(ids.emplace(text).second);
    }
    for (const auto& [file, content] : before)
    {
        if (content)
        {
            EXPECT_EQ(first.at("inputs").at(plugin::PathToUtf8(file, true)),
                      ddc::HashBytes(std::as_bytes(std::span{*content})).ToHex());
        }
    }
    const auto project = plugin::PathToUtf8(Project());
    const auto build = plugin::PathToUtf8(Build());
    const std::array<std::string_view, 5> args{"export", "--project", project, "--build-root", build};
    ASSERT_EQ(RunAssetMigration(args), 0);
    EXPECT_EQ(ReadCookFile(path), bytes);
    const auto reloaded = LoadMigration(Project(), path);
    ASSERT_TRUE(reloaded) << reloaded.error();
    EXPECT_EQ(Json(reloaded->Ids), first.at("ids"));
    const auto copy = WorkspaceRoot() / "Relocated";
    std::error_code error;
    fs::copy(Root(), copy, fs::copy_options::recursive, error);
    ASSERT_FALSE(error) << error.message();
    const auto replay = LoadMigration(copy / "Project.toml", path);
    ASSERT_TRUE(replay) << replay.error();
    EXPECT_EQ(replay->Ids, reloaded->Ids);
    EXPECT_EQ(replay->Project.parent_path(), copy);
    ASSERT_TRUE(ExportMigration(*replay, Build() / "retry"));
    EXPECT_EQ(ReadCookFile(Build() / "retry/Migration/plan.json"), bytes);
    AssetTree after;
    CaptureAssetTree(Root(), after);
    EXPECT_EQ(after, before);
    const auto buffer = Root() / "Assets/Meshes/wall-data.bin";
    auto changed = ReadCookFile(buffer);
    ASSERT_FALSE(changed.empty());
    const auto original = changed;
    changed.front() = changed.front() == 'x' ? 'y' : 'x';
    WriteAssetFixture(buffer, changed);
    EXPECT_FALSE(LoadMigration(Project(), path));
    EXPECT_FALSE(ExportMigration(*plan, Build() / "other"));
    EXPECT_NE(RunAssetMigration(args), 0);
    EXPECT_EQ(ReadCookFile(path), bytes);
    WriteAssetFixture(buffer, original);
    auto corrupt = first;
    corrupt.at("materials").at("Textures/tile.png") = "../../Project.toml";
    WriteAssetFixture(path, corrupt.dump());
    EXPECT_FALSE(LoadMigration(Project(), path));
    WriteAssetFixture(path, R"({"version":0,)" + bytes.substr(1));
    EXPECT_FALSE(LoadMigration(Project(), path));
    corrupt = first;
    corrupt.at("ids").at("Meshes/wall.gltf") = first.at("ids").at("Textures/tile.png");
    WriteAssetFixture(path, corrupt.dump());
    EXPECT_FALSE(LoadMigration(Project(), path));
    EXPECT_FALSE(ExportMigration(*plan, Build()));
    EXPECT_FALSE(ExportMigration(*plan, Root() / "Assets"));
    auto alteredPlan = *plan;
    alteredPlan.Materials.at("Textures/tile.png") = "../Project.toml";
    EXPECT_FALSE(ExportMigration(alteredPlan, Build() / "tampered"));
}

TEST_F(AssetMigration, RelativeReplayCannotWriteIntoAssets)
{
    auto plan = InspectMigration(Project());
    ASSERT_TRUE(plan) << plan.error();
    std::error_code error;
    plan->Project = fs::relative(Project(), fs::current_path(error), error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(plan->Project.is_relative());
    ASSERT_TRUE(ExportMigration(*plan, Build()));
    AssetTree before;
    CaptureAssetTree(Root(), before);
    EXPECT_FALSE(ExportMigration(*plan, Root() / "Assets"));
    AssetTree after;
    CaptureAssetTree(Root(), after);
    EXPECT_EQ(after, before);
}

TEST_F(AssetMigration, MaterialParentMustBeCompatible)
{
    const auto parent = Root() / "Assets/Materials";
    WriteAssetFixture(parent, "occupied");
    const auto check = [&]
    {
        const auto plan = InspectMigration(Project());
        ASSERT_TRUE(plan) << plan.error();
        EXPECT_TRUE(
            std::ranges::any_of(plan->Conflicts, [](const auto& issue) { return issue.contains("Assets/Materials"); }))
            << testing::PrintToString(plan->Conflicts);
        EXPECT_FALSE(ExportMigration(*plan, Build()));
    };
    check();
    std::error_code error;
    fs::rename(parent, Root() / "Assets/occupied.txt", error);
    ASSERT_FALSE(error);
    fs::create_directory(Root() / "Assets/materials", error);
    ASSERT_FALSE(error);
    check();
    fs::rename(Root() / "Assets/materials", Root() / "Assets/other", error);
    ASSERT_FALSE(error);
    fs::create_directory(parent, error);
    ASSERT_FALSE(error);
    const auto valid = InspectMigration(Project());
    ASSERT_TRUE(valid);
    EXPECT_TRUE(valid->Conflicts.empty()) << testing::PrintToString(valid->Conflicts);
}

TEST_F(AssetMigration, MissingRegistrationRetainsCallSites)
{
    std::error_code error;
    fs::rename(Root() / "Assets/Meshes/right-panel.gltf", Root() / "BuildMissingMesh", error);
    ASSERT_FALSE(error);
    const auto plan = InspectMigration(Project());
    ASSERT_TRUE(plan) << plan.error();
    EXPECT_TRUE(plan->Registered.contains("Meshes/right-panel.gltf"));
    EXPECT_TRUE(
        std::ranges::any_of(plan->Conflicts, [](const auto& issue)
                            { return issue.contains("Project.toml") && issue.contains("Meshes/right-panel.gltf"); }));
    EXPECT_TRUE(std::ranges::any_of(
        plan->CallSites, [](const auto& site)
        { return site.File == "Source/OriginGame/RetainedScene.cpp" && site.Value == "Meshes/right-panel.gltf"; }));
    EXPECT_FALSE(ExportMigration(*plan, Build()));
}

TEST_F(AssetMigration, Conflicts)
{
    const auto assets = Root() / "Assets";
    WriteAssetFixture(assets / "Textures/tile.png.meta", asset_tools::test::kOriginTileMeta);
    WriteAssetFixture(assets / "Textures/brick.png.meta", asset_tools::test::kOriginTileMeta);
    WriteAssetFixture(assets / "Meshes/wall.gltf.meta", "{}");
    WriteAssetFixture(assets / "Materials/tile.material", "{}");
    WriteAssetFixture(assets / "Scenes/origin.scene", "occupied");
    WriteAssetFixture(assets / "Meshes/right-panel.gltf",
                      R"({"asset":{"version":"2.0"},"buffers":[{"uri":"../../Project.toml","byteLength":1}]})");
    const auto scene = assets / "Scenes/origin.scene.json";
    auto json = Json::parse(ReadCookFile(scene), nullptr, false);
    json.at("overrides").at(0).at("field") = "00000000000000000000000000000003";
    WriteAssetFixture(scene, json.dump());
    std::error_code error;
    fs::create_hard_link(assets / "Textures/tile.png", assets / "Textures/alias.png", error);
    ASSERT_FALSE(error);
    const auto plan = InspectMigration(Project());
    ASSERT_TRUE(plan) << plan.error();
    for (const auto* location : {
             "tile.png.meta",
             "brick.png.meta",
             "wall.gltf.meta",
             "tile.material",
             "origin.scene",
             "/overrides/0",
             "alias.png",
             "/buffers/0/uri",
         })
    {
        EXPECT_TRUE(
            std::ranges::any_of(plan->Conflicts, [location](const auto& issue) { return issue.contains(location); }))
            << location << testing::PrintToString(plan->Conflicts);
    }
    EXPECT_FALSE(ExportMigration(*plan, Build()));
    EXPECT_FALSE(fs::exists(Build() / "Migration/plan.json", error));
    EXPECT_FALSE(error);
}
} // namespace
} // namespace pg::build::test
