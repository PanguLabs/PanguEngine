#pragma once

#include "AssetAnalysis.h"
#include "AssetRegistryFixture.h"
#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace pg::asset_tools::test
{
inline constexpr ImporterDescription kFixtureMesh{
    .Name = "FixtureMesh",
    .SourceSuffix = ".gltf",
    .Kind = AssetKind::kMesh,
    .UsesProductMap = true,
    .DefaultMaxSize = {},
};
inline constexpr std::string_view kGltf = R"({"asset":{"version":"2.0"}})";
inline constexpr std::string_view kPreset = R"({"version":1,"asset":"00000000000000000000000000007001",
    "importer":"BaseColorTexture","settings":{"maxSize":4096},"platforms":{"Android":{"maxSize":2048}}})";

class AssetAnalysis : public AssetWorkspace
{
protected:
    void Write(const fs::path& path, std::string_view bytes) { WriteAssetFixture(WorkspaceRoot() / path, bytes); }

    [[nodiscard]] SourceAnalysis Analyze(std::string_view key, AnalysisContext context = {})
    {
        const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
        AssetTree before;
        AssetTree after;
        CaptureAssetTree(WorkspaceRoot(), before);
        const auto scan = ScanAssets(mounts);
        EXPECT_TRUE(scan.Complete);
        const auto file = std::ranges::find(scan.Files, key, &FileRecord::Key);
        if (file == scan.Files.end())
        {
            ADD_FAILURE() << key;
            return {};
        }
        context.Files = scan.Files;
        auto result = AnalyzeSource(*file, context);
        CaptureAssetTree(WorkspaceRoot(), after);
        EXPECT_EQ(before, after);
        return result;
    }
};
} // namespace pg::asset_tools::test
