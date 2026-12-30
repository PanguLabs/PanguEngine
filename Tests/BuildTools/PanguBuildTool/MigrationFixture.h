#pragma once

#include "AssetMigration.h"
#include "BuiltinCookFixture.h"
#include "MigrationDocuments.h"
#include "PathEncoding.h"

#include <TestWorkspace.h>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>

namespace pg::build::test
{
struct MigrationFixture
{
    fs::path Root;
    fs::path Copy;
    fs::path Stage;
    fs::path Request;
    fs::path PlanFile;
    MigrationPlan Plan;
    Json Policy;

    void Prepare()
    {
        std::error_code error;
        const auto base = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto workspace = pg::test::CreateTestWorkspace(base, std::to_string(stamp));
        ASSERT_TRUE(workspace);
        Root = *workspace;
        Copy = Root / "Copy";
        Stage = Root / "Migration/Staged";
        Request = Root / "Migration/Validation/request.json";
        PlanFile = Root / "Migration/plan.json";
        const fs::path engine{PANGU_FORGE_FIXTURE_ROOT};
        fs::create_directory(Copy, error);
        ASSERT_FALSE(error);
        for (const auto* key : {"Project.toml", "Assets", "Source", "Shaders", "Tests", "CMakeLists.txt"})
        {
            fs::copy(engine / "Projects/OriginGame" / key, Copy / key, fs::copy_options::recursive, error);
            ASSERT_FALSE(error) << key << error.message();
        }
        const auto preview = InspectMigration(Copy / "Project.toml");
        ASSERT_TRUE(preview) << preview.error();
        ASSERT_TRUE(ExportMigration(*preview, Root));
        const auto plan = LoadMigration(Copy / "Project.toml", PlanFile);
        ASSERT_TRUE(plan) << plan.error();
        Plan = *plan;
        const auto staged = StageMigration(Plan, Stage);
        ASSERT_TRUE(staged) << staged.error();
        Policy = Json::parse(ReadCookFile(Stage / "AssetStage.json"), nullptr, false);
        ASSERT_TRUE(Policy.is_object());
        Policy.emplace("projectId", Plan.Ids.at("Project.toml"));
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
} // namespace pg::build::test
