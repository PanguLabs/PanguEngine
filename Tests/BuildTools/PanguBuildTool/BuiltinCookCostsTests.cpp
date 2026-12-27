#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"

#include "ForgeCook.h"
#include <AssetIdentity.h>
#include <AssetRegistryFixture.h>
#include <DerivedDataCache.h>
#include <TestWorkspace.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build::test
{
namespace
{
constexpr std::size_t kTextureCount = 1000;
constexpr std::uint64_t kTextureIdBase = 0x10000;
constexpr std::string_view kTextureGenerator = "builtin.texture";
constexpr std::array<std::string_view, 1> kTextureDirectories{"/Game/CostTextures"};

// 4×4 RGB，全部像素为 (0, 32, 248)。
constexpr auto kEditedPng = std::to_array(
    "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52\x00\x00\x00\x04\x00\x00\x00\x04"
    "\x08\x02\x00\x00\x00\x26\x93\x09\x29\x00\x00\x00\x3f\x49\x44\x41\x54\x78\x01\x01\x34\x00\xcb\xff"
    "\x00\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8"
    "\x00\x20\xf8\x00\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x20\xf8\x00\x00\x20\xf8\x00\x20\xf8"
    "\x00\x20\xf8\x00\x20\xf8\xb7\xc3\x11\x81\x3b\x78\x1a\xb5\x00\x00\x00\x00\x49\x45\x4e\x44\xae\x42\x60\x82");

void PrepareOrigin(const CookWorkspace& workspace, const fs::path& origin)
{
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    ASSERT_NO_FATAL_FAILURE(asset_tools::test::WriteOriginFixture(workspace.Assets()));
    for (const auto* file : {"Textures/brick.png", "Textures/tile.png", "Meshes/wall.gltf", "Meshes/wall-data.bin"})
    {
        const auto bytes = ReadCookFile(origin / file);
        ASSERT_FALSE(bytes.empty()) << file;
        workspace.Write(file, bytes);
    }
}

[[nodiscard]] std::string TexturePath(std::size_t index)
{
    return std::format("CostTextures/texture-{:04}.png", index);
}

void WriteTextures(const CookWorkspace& workspace, const fs::path& origin)
{
    const auto brick = ReadCookFile(origin / "Textures/brick.png");
    const auto tile = ReadCookFile(origin / "Textures/tile.png");
    ASSERT_NE(brick, tile);
    for (std::size_t index{}; index < kTextureCount; ++index)
    {
        const auto path = TexturePath(index);
        workspace.Write(path, index == 0 ? tile : brick);
        workspace.Write(path + ".meta",
                        Json{
                            {"version", 1},
                            {"asset", FormatAssetId({.Low = kTextureIdBase + index})},
                            {"importer", "BaseColorTexture"},
                            {"settings", Json::object()},
                        }
                            .dump());
    }
}

[[nodiscard]] Json Costs(const CookReport& report)
{
    const auto& scan = report.ScanCosts;
    const auto bytes = [](std::optional<std::uint64_t> value) -> Json { return value ? Json(*value) : Json(nullptr); };
    auto encoded = Json::array();
    for (const auto& task : report.Encoded)
    {
        encoded.push_back({{"source", task.SourceKey}, {"generator", task.Generator}});
    }
    return {
        {"enumeratedFiles", report.ScanStatistics.FileCount},
        {"enumeratedDigestBytes", scan.EnumeratedDigestBytes},
        {"enumerationNs", scan.Enumeration.count()},
        {"analysisNs", scan.Analysis.count()},
        {"analysisHits", report.AnalysisCache.HitKeys.size()},
        {"graphNs", scan.Graph.count()},
        {"databaseReadNs", scan.CacheRead.count()},
        {"databaseWriteNs", scan.CacheWrite.count()},
        {"databaseBytes", bytes(report.AnalysisDatabaseBytes)},
        {"peakProcessResidentBytes", bytes(report.PeakProcessResidentBytes)},
        {"ddcTaskHits", report.TaskHits},
        {"ddcUniqueObjects", bytes(report.UniqueObjects)},
        {"casNewBytes", report.CasBytesWritten},
        {"casReusedBytes", report.CasBytesReused},
        {"engineDomainOccupiedBytes", bytes(report.EngineDomainOccupiedBytes)},
        {"projectDomainOccupiedBytes", bytes(report.ProjectDomainOccupiedBytes)},
        {"encoded", std::move(encoded)},
        {"encodeNs", report.EncodingTime.count()},
        {"converterStarts", report.ConverterStarts},
        {"candidateMemberBytes", report.CandidateMemberBytes},
        {"totalNs", report.TotalTime.count()},
    };
}

void ExpectMeasuredMembers(const CookReport& report, const CookReceipt& receipt)
{
    const auto measuredMemberBytes =
        std::accumulate(receipt.MemberBytes.begin(), receipt.MemberBytes.end(), std::uint64_t{},
                        [](std::uint64_t total, const auto& item) { return total + item.second.size(); });
    const auto reportedCandidateBytes = report.CandidateMemberBytes;
    EXPECT_EQ(reportedCandidateBytes, measuredMemberBytes);
}

void Measure(const CookWorkspace& workspace, ForgeTools forge, bool withTextures)
{
    auto request = workspace.Request();
    request.Forge = std::move(forge);
    if (withTextures)
    {
        request.Selection.AlwaysCook.Directories = kTextureDirectories;
    }
    CookReceipt coldFiles;
    const auto cold = RunCook(request, coldFiles);
    ASSERT_TRUE(cold) << Explain(cold.error());

    const auto selectedTextures = std::ranges::count_if(
        cold->TaskKeys,
        [](const auto& item)
        {
            return item.first.Generator == kTextureGenerator && item.first.SourceKey.starts_with("/Game/costtextures/");
        });
    const auto selectedTextureKeys = std::ranges::count_if(cold->TaskKeys, [](const auto& item)
                                                           { return item.first.Generator == kTextureGenerator; });
    if (withTextures)
    {
        EXPECT_EQ(selectedTextures, 1000U);
        std::set<std::string> textureKeys;
        for (const auto& [id, key] : cold->TaskKeys)
        {
            if (id.SourceKey.starts_with("/Game/costtextures/"))
            {
                textureKeys.insert(key.ToHex());
            }
        }
        EXPECT_EQ(textureKeys.size(), 2U);
        EXPECT_GE(cold->TaskHits, kTextureCount - textureKeys.size());
    }
    EXPECT_GT(selectedTextureKeys, 0U);
    EXPECT_GT(cold->ConverterStarts, 0U);
    EXPECT_GT(cold->ScanCosts.EnumeratedDigestBytes, 0U);
    EXPECT_GT(cold->AnalysisDatabaseBytes, 0U);
    EXPECT_GT(cold->PeakProcessResidentBytes, 0U);
    EXPECT_GT(cold->UniqueObjects, 0U);
    EXPECT_GT(cold->CasBytesWritten, 0U);
    EXPECT_GT(cold->ProjectDomainOccupiedBytes, 0U);

    CookReceipt hotFiles;
    const auto hot = RunCook(request, hotFiles);
    ASSERT_TRUE(hot) << Explain(hot.error());
    const auto hotConversions = hot->ConverterStarts;
    EXPECT_EQ(hotConversions, 0U);
    EXPECT_TRUE(hot->Encoded.empty());
    EXPECT_EQ(hot->TaskHits, hot->TaskKeys.size());
    EXPECT_FALSE(hot->AnalysisCache.HitKeys.empty());
    EXPECT_EQ(hot->CasBytesWritten, 0U);
    ExpectParity(*cold, coldFiles, *hot, hotFiles);

    const std::string changed = withTextures ? TexturePath(0) : "Textures/tile.png";
    workspace.Write(changed, std::string_view{kEditedPng.data(), kEditedPng.size() - 1U});
    CookReceipt editedFiles;
    const auto edited = RunCook(request, editedFiles);
    ASSERT_TRUE(edited) << Explain(edited.error());
    const auto editedConversions = edited->ConverterStarts;
    EXPECT_EQ(editedConversions, 1U);
    EXPECT_EQ(edited->Encoded.size(), 1U);
    const CookTaskId editedTask{
        .SourceKey = withTextures ? "/Game/costtextures/texture-0000.png" : "/Game/textures/tile.png",
        .Generator = std::string(kTextureGenerator),
    };
    EXPECT_TRUE(edited->Encoded.contains(editedTask));

    request.Cache.Mode = ddc::CacheMode::kDisabled;
    request.Scan.Cache.Directory = workspace.Work() / "CleanDatabase";
    CookReceipt cleanEditedFiles;
    std::set<CookTaskId> observedGeneratorCalls;
    const auto clean = RunCook(request, cleanEditedFiles, [&](const CookTaskId& task, ddc::Value&)
                               { EXPECT_TRUE(observedGeneratorCalls.insert(task).second); });
    ASSERT_TRUE(clean) << Explain(clean.error());
    const auto& reportedEncodedSet = clean->Encoded;
    EXPECT_EQ(reportedEncodedSet, observedGeneratorCalls);
    const auto& editedMembers = editedFiles.MemberBytes;
    const auto& cleanEditedMembers = cleanEditedFiles.MemberBytes;
    EXPECT_EQ(editedMembers, cleanEditedMembers);
    ExpectParity(*clean, cleanEditedFiles, *edited, editedFiles);
    ExpectMeasuredMembers(*cold, coldFiles);
    ExpectMeasuredMembers(*hot, hotFiles);
    ExpectMeasuredMembers(*edited, editedFiles);
    ExpectMeasuredMembers(*clean, cleanEditedFiles);

    WriteAssetFixture(workspace.Work() / "costs.json",
                      Json{
                          {"selectedExpansionTextures", selectedTextures},
                          {"selectedTotalTextures", selectedTextureKeys},
                          {"cold", Costs(*cold)},
                          {"hot", Costs(*hot)},
                          {"edited", Costs(*edited)},
                          {"cleanEdited", Costs(*clean)},
                      }
                          .dump(2));
}

TEST(BuiltinCookCosts, OriginAndTexture1000)
{
    std::error_code error;
    const auto cwd = fs::current_path(error);
    ASSERT_FALSE(error);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = pg::test::CreateTestWorkspace(cwd, "Costs-" + std::to_string(stamp));
    ASSERT_TRUE(directory);
    const fs::path source{PANGU_FORGE_FIXTURE_ROOT};
    const auto origin = source / "Projects/OriginGame/Assets";
    const auto forge =
        LoadForgeTools(PANGU_RENDER_ASSET_TOOL, PANGU_FORGE_CONVERTER,
                       source / "Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch");
    ASSERT_TRUE(forge) << Explain(forge.error());

    const CookWorkspace originWorkspace(*directory / "Origin");
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(originWorkspace, origin));
    ASSERT_NO_FATAL_FAILURE(Measure(originWorkspace, *forge, false));

    const CookWorkspace textureWorkspace(*directory / "Texture1000");
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(textureWorkspace, origin));
    ASSERT_NO_FATAL_FAILURE(WriteTextures(textureWorkspace, origin));
    ASSERT_NO_FATAL_FAILURE(Measure(textureWorkspace, *forge, true));
}
} // namespace
} // namespace pg::build::test
