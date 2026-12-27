#include "AssetDatabaseProcess.h"
#include "AssetInspection.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string_view>

namespace pg::asset_tools::test
{
namespace
{
using Json = nlohmann::json;

class AssetInspection : public AssetWorkspace
{
protected:
    void RunInspection(const fs::path& assets, const fs::path& cache, std::string_view mode, Json& output) const
    {
        const auto report = WorkspaceRoot() / "inspection.json";
        ASSERT_EQ(RunWorker(assets, cache, report, mode, "inspection"), 0);
        ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(report, output));
    }
};

TEST_F(AssetInspection, DiskView)
{
    const auto assets = WorkspaceRoot() / "Assets";
    const auto cache = WorkspaceRoot() / "Build" / "AssetDatabase";
    const RegistryFixtureInputs inputs(assets);
    ASSERT_NO_FATAL_FAILURE(ExerciseRegistryFixture(
        assets, [&](RegistryFixtureState state)
        { ASSERT_NO_FATAL_FAILURE(ExpectRegistryView(build::InspectAssets(inputs.Request()), state)); }));

    auto unconfigured = inputs.Request();
    unconfigured.Analysis.Domains = nullptr;
    const auto unchecked = build::InspectAssets(unconfigured);
    EXPECT_TRUE(std::ranges::any_of(unchecked.GlobalIssues,
                                    [](const AssetIssue& issue)
                                    {
                                        return issue.Category == AssetIssueCategory::kInvalidDomain &&
                                               issue.Key == "/Game" && issue.Location == "/owner";
                                    }));

    Json cold;
    Json written;
    Json warm;
    ASSERT_NO_FATAL_FAILURE(RunInspection(assets, cache, "disabled", cold));
    ASSERT_NO_FATAL_FAILURE(RunInspection(assets, cache, "write", written));
    ASSERT_NO_FATAL_FAILURE(RunInspection(assets, cache, "read", warm));
    EXPECT_EQ(written.at("snapshot"), cold.at("snapshot"));
    EXPECT_EQ(warm.at("snapshot"), cold.at("snapshot"));
    EXPECT_EQ(written.at("write"), AssetCacheWrite::kWritten);
    EXPECT_EQ(warm.at("read"), AssetCacheRead::kReady);
    EXPECT_EQ(warm.at("write"), AssetCacheWrite::kReadOnly);
    EXPECT_EQ(warm.at("hits"),
              (Json{"/Game/input/gameplay.input", "/Game/materials/brick.material", "/Game/materials/tile.material",
                    "/Game/moved/wall.gltf", "/Game/prefabs/panel.prefab", "/Game/scenes/origin.scene",
                    "/Game/textures/brick.png", "/Game/textures/tile.png"}));
}

constexpr std::size_t kExtraTexturePairs = 998;

void WriteExtraTextures(const fs::path& assets)
{
    constexpr std::uint32_t kFirstId = 0x8000;
    for (std::size_t index = 0; index < kExtraTexturePairs; ++index)
    {
        const auto texture = assets / "Bulk" / std::format("texture-{:04}.png", index);
        auto sidecar = texture;
        sidecar += ".meta";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(texture, "EEEE"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
            sidecar, std::format(R"({{"version":1,"asset":"{:032x}","importer":"BaseColorTexture","settings":{{}}}})",
                                 kFirstId + index)));
    }
}

TEST_F(AssetInspection, ScanCosts)
{
    constexpr std::array<std::string_view, 2> kDatasets{"Origin", "Texture1000"};
    constexpr std::array<std::string_view, 3> kPasses{"cold", "unchanged", "modified"};
    auto samples = Json::array();
    for (const auto dataset : kDatasets)
    {
        SCOPED_TRACE(dataset);
        const auto root = WorkspaceRoot() / dataset;
        const auto assets = root / "Assets";
        const auto cache = root / "AssetDatabase";
        ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(assets));
        const bool expanded = dataset == "Texture1000";
        if (expanded)
        {
            ASSERT_NO_FATAL_FAILURE(WriteExtraTextures(assets));
        }
        AssetTree tree;
        ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(assets, tree));
        std::size_t digestBytes{};
        for (const auto& [path, bytes] : tree)
        {
            if (bytes && path != fs::path("Meshes/wall-data.bin"))
            {
                digestBytes += bytes->size();
            }
        }
        const std::size_t expectedFiles = 11 + (expanded ? 2 * kExtraTexturePairs : 0);
        const std::size_t expectedSources = 8 + (expanded ? kExtraTexturePairs : 0);
        for (const auto pass : kPasses)
        {
            SCOPED_TRACE(pass);
            if (pass == "modified")
            {
                ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(assets / "Textures/brick.png", "CHGD"));
            }
            Json output;
            ASSERT_NO_FATAL_FAILURE(RunInspection(assets, cache, "write", output));
            const auto& snapshot = output.at("snapshot");
            const auto& costs = output.at("costs");
            const auto& hits = output.at("hits");
            EXPECT_TRUE(snapshot.at("issues").empty());
            EXPECT_EQ(snapshot.at("counts").at(0), expectedFiles);
            EXPECT_EQ(snapshot.at("counts").at(1), expectedSources);
            EXPECT_EQ(costs.at("digestBytes"), digestBytes);
            EXPECT_EQ(hits.size(), pass == "cold" ? 0U : expectedSources - (pass == "modified" ? 1U : 0U));
            if (pass == "modified")
            {
                EXPECT_FALSE(std::ranges::contains(hits, Json("/Game/textures/brick.png")));
            }
            EXPECT_EQ(output.at("read"), pass == "cold" ? AssetCacheRead::kMissing : AssetCacheRead::kReady);
            EXPECT_EQ(output.at("write"),
                      pass == "unchanged" ? AssetCacheWrite::kUnchanged : AssetCacheWrite::kWritten);
            EXPECT_GT(costs.at("cacheBytes").get<std::uint64_t>(), 0U);
            EXPECT_GT(costs.at("peakResidentBytes").get<std::uint64_t>(), 0U);
            samples.push_back({
                {"dataset", dataset},
                {"phase", pass},
                {"files", expectedFiles},
                {"hits", hits.size()},
                {"costs", costs},
            });
            std::cout << "ScanCosts " << dataset << ' ' << pass << " files=" << expectedFiles << " hits=" << hits.size()
                      << ' ' << costs.dump() << '\n';
        }
    }
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "scan-costs.json", samples.dump(2)));
}
} // namespace
} // namespace pg::asset_tools::test
