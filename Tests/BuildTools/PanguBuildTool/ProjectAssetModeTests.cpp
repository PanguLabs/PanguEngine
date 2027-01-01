#include "BuiltinCookFixture.h"
#include "CookProcess.h"
#include "PathEncoding.h"
#include "StageFixture.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::build::test
{
namespace
{
using ProjectAssetMode = StageFixture;

TEST_F(ProjectAssetMode, FormalFixtures)
{
    const auto tests = fs::path{__FILE__}.parent_path().parent_path().parent_path();
    struct Fixture
    {
        std::string_view Path;
        std::string_view Module;
        std::string_view Roots;
        std::string_view Activations;
    };
    constexpr std::array kFixtures{
        Fixture{
            .Path = "SceneGraph/Fixtures/Docking",
            .Module = "OriginGame",
            .Roots = R"(["00000000000000000000000000000100"])",
            .Activations = "[]",
        },
        Fixture{
            .Path = "Input/Fixtures/InputProject",
            .Module = "X2Game",
            .Roots = R"(["02000000000000000000000000000000"])",
            .Activations = R"([{"id":"01000000000000000000000000000000","priority":0}])",
        },
        Fixture{
            .Path = "Input/Fixtures/Deployment",
            .Module = "FixtureGame",
            .Roots = "[]",
            .Activations =
                R"([{"id":"00000000000000000000000000000002","priority":-1},{"id":"00000000000000000000000000000001","priority":2}])",
        },
        Fixture{
            .Path = "Window/Fixtures/WindowProject",
            .Module = "WindowGame",
            .Roots = R"(["00000000000000000000000000000100","00000000000000000000000000000002"])",
            .Activations = R"([{"id":"00000000000000000000000000000001","priority":0}])",
        },
    };
    unsigned stageCount{};
    unsigned registrationCount{};
    std::set<std::string> ids;
    for (const auto& fixture : kFixtures)
    {
        SCOPED_TRACE(fixture.Path);
        const auto project =
            TestRoot() / fixture.Module / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::error_code error;
        fs::create_directories(project.parent_path(), error);
        ASSERT_FALSE(error);
        fs::copy(tests / fixture.Path, project, fs::copy_options::recursive, error);
        ASSERT_FALSE(error) << error.message();
        fs::create_directories(project / "Source" / fixture.Module, error);
        ASSERT_FALSE(error);
        const auto script = TestRoot() / "fixtures.cmake";
        WriteAssetFixture(script,
                          "include([==[" + plugin::PathToUtf8(tests / "SceneGraph/SceneProjectFixture.cmake", true) +
                              "]==])\nset(project [==[" + plugin::PathToUtf8(project, true) +
                              "]==])\npangu_generate_fixture_assets(\"$"
                              "{project}\")\n"
                              "execute_process(COMMAND [==[" +
                              std::string(PANGU_COOK_EXE) +
                              "]==] projects --engine-root . --project \"$"
                              "{project}/Project.toml\" OUTPUT_FILE description.json COMMAND_ERROR_IS_FATAL ANY)\n");
        ASSERT_EQ(RunCMakeScript(script), 0);
        const auto descriptions = Json::parse(ReadCookFile("description.json"), nullptr, false);
        ASSERT_TRUE(descriptions.is_array() && descriptions.size() == 1);
        const auto& description = descriptions.at(0);
        if (description.contains("assets") || description.contains("input"))
        {
            ++registrationCount;
        }
        if (!description.at("assetPolicy").is_string())
        {
            ADD_FAILURE() << "项目仍使用旧登记";
            continue;
        }
        ++stageCount;
        EXPECT_TRUE(ids.insert(description.at("projectId").get<std::string>()).second);
        const auto policyPath = project / "AssetStage.json";
        EXPECT_EQ(description.at("assetPolicy"), plugin::PathToUtf8(policyPath, true));
        const auto policy = Json::parse(ReadCookFile(policyPath), nullptr, false);
        ASSERT_TRUE(policy.is_object());
        EXPECT_EQ(policy.at("projectId"), description.at("projectId"));
        EXPECT_EQ(policy.at("cook").at("roots"), Json::parse(fixture.Roots));
        const auto& activations = policy.at("initialMappings");
        const auto originalActivations = Json::parse(fixture.Activations);
        EXPECT_EQ(activations, originalActivations);
        std::set<std::string> assets;
        for (const auto& file : fs::recursive_directory_iterator(project / "Assets", error))
        {
            const auto ext = file.path().extension();
            if (ext == ".input" || ext == ".scene" || ext == ".prefab")
            {
                const auto document = Json::parse(ReadCookFile(file.path()), nullptr, false);
                ASSERT_TRUE(document.is_object());
                EXPECT_EQ(document.at("version"), 2);
                EXPECT_TRUE(assets.insert(document.at("asset").get<std::string>()).second);
            }
        }
        ASSERT_FALSE(error);
        for (const auto& root : policy.at("cook").at("roots"))
        {
            EXPECT_TRUE(assets.contains(root.get<std::string>()));
        }
        for (const auto& activation : activations)
        {
            EXPECT_TRUE(assets.contains(activation.at("id").get<std::string>()));
        }
        if (fixture.Module == "OriginGame")
        {
            EXPECT_TRUE(assets.contains("00000000000000000000000000000200"));
            EXPECT_TRUE(assets.contains("00000000000000000000000000000300"));
        }
    }
    EXPECT_EQ(stageCount, 4U);
    EXPECT_EQ(registrationCount, 0U);
}

Json Select(const fs::path& directory, std::string_view options = "", bool success = true)
{
    const auto path = [](const fs::path& file) { return plugin::PathToUtf8(file, true); };
    const auto script = directory.parent_path() / "launch.cmake";
    WriteAssetFixture(script, "execute_process(COMMAND [==[" + std::string(PANGU_COOK_EXE) +
                                  "]==] projects --engine-root . --project [==[" + path(directory / "Project.toml") +
                                  "]==] " + std::string(options) +
                                  " OUTPUT_FILE stdout ERROR_FILE stderr RESULT_VARIABLE result)\n"
                                  "file(WRITE status \"$"
                                  "{result}\")\n");
    EXPECT_EQ(RunCMakeScript(script), 0);
    EXPECT_EQ(ReadCookFile("status"), success ? "0" : "1") << ReadCookFile("stderr");
    auto output = Json::parse(ReadCookFile("stdout"), nullptr, false);
    if (!success)
    {
        EXPECT_TRUE(output.is_discarded());
        return Json{};
    }
    EXPECT_TRUE(output.is_array() && output.size() == 1 && output.at(0).contains("assetPolicy"));
    return output.is_array() && output.size() == 1 ? output.at(0) : Json{};
}

TEST_F(ProjectAssetMode, Selection)
{
    const auto root = TestRoot() / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto project = root / "Game A";
    const auto shell = root / "Game B";
    const auto policy = project / "AssetStage.json";
    const auto manifest = project / "Project.toml";
    const std::string modules = "[modules]\ngame='Sample'\n";
    const std::string empty = "[project]\nname='Sample'\n" + modules;
    const std::string staged = "[project]\nname='Sample'\nid='00000000000000000000000000000001'\n" + modules;
    const Json request = Json::parse(R"({
        "version":1, "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game"}],
        "owners":[{"domain":"Project","id":"game","declarationKey":"/Project.toml"}],
        "initialMappings":[], "cook":{"roots":[]},
        "window":{"title":"Stage","width":640,"height":480,"mode":"Windowed","resizable":true}
    })");
    std::error_code error;
    for (const auto& directory : {project, shell})
    {
        ASSERT_TRUE(fs::create_directories(directory / "Source/Sample", error));
    }
    ASSERT_TRUE(fs::create_directory(project / "Assets", error));
    WriteAssetFixture(manifest, staged);
    WriteAssetFixture(shell / "Project.toml", empty);
    WriteAssetFixture(policy, request.dump());
    const auto selected = Select(project);
    ASSERT_TRUE(selected.contains("assetPolicy"));
    EXPECT_EQ(selected.at("assetPolicy"), plugin::PathToUtf8(policy, true));
    ASSERT_TRUE(selected.contains("window"));
    EXPECT_EQ(selected.at("window").at("title"), "Stage");
    EXPECT_EQ(Select(project, "--asset-mode stage"), selected);
    const auto noAssets = Select(shell);
    ASSERT_TRUE(noAssets.contains("assetPolicy"));
    EXPECT_TRUE(noAssets.at("assetPolicy").is_null());
    Select(shell, "--asset-mode stage", false);
    EXPECT_EQ(Select(project), selected);
    WriteAssetFixture(project / "Override.json", request.dump());
    WriteAssetFixture(policy, "{");
    Select(project, "", false);
    const auto overridden = Select(project, "--asset-mode stage --asset-policy Override.json");
    ASSERT_TRUE(overridden.contains("assetPolicy"));
    EXPECT_EQ(overridden.at("assetPolicy"), plugin::PathToUtf8(project / "Override.json", true));
    auto wrong = request;
    wrong.emplace("target", "Windows");
    WriteAssetFixture(policy, wrong.dump());
    Select(project, "--target Android", false);
    Select(project, "--target Windows");
    wrong = request;
    wrong.emplace("projectId", "00000000000000000000000000000002");
    WriteAssetFixture(policy, wrong.dump());
    Select(project, "", false);
    wrong = request;
    wrong.at("mounts").at(0).at("physicalRoot") = "../Game B";
    WriteAssetFixture(policy, wrong.dump());
    Select(project, "", false);
    ASSERT_TRUE(fs::remove(policy, error));
    Select(project, "", false);
    for (const auto* name : {"lone.png", "lone.gltf", "Sub/lone.PnG", "Sub/lone.Gltf", "extra.SCENE", "other.MeTa"})
    {
        SCOPED_TRACE(name);
        const auto source = shell / "Assets" / name;
        WriteAssetFixture(source, "unregistered");
        Select(shell, "", false);
        EXPECT_TRUE(ReadCookFile("stderr").contains("Author assets require AssetStage.json"));
        ASSERT_TRUE(fs::remove(source, error));
    }
}
} // namespace
} // namespace pg::build::test
