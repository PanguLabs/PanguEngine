#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "PathEncoding.h"
#include "TestWorkspace.h"

#include <AssetIdentity.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <array>
#include <chrono>
#include <expected>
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

#ifdef PANGU_COOK_EXE
#include "CookProcess.h"
#endif

#ifdef PANGU_FORGE_FIXTURE_ROOT
#include "AssetFixture.h"
#include "BuiltinBuilder.h"
#include "CookCandidate.h"
#include "ForgeCook.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetRegistry.h>
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <ranges>
#include <stop_token>
#include <vector>
#endif

namespace pg::build::test
{
namespace
{
class BuiltinCook : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = pg::test::CreateTestWorkspace(cwd, "Cook-" + std::to_string(stamp));
        ASSERT_TRUE(directory);
        Root = *directory;
    }

    [[nodiscard]] const fs::path& TestRoot() const { return Root; }

private:
    fs::path Root;
};

#ifdef PANGU_COOK_EXE
[[nodiscard]] Json RequestJson(const BuiltinCookRequest& request)
{
    const auto path = [](const fs::path& value) { return plugin::PathToUtf8(value, true); };
    auto mounts = Json::array();
    for (const auto& mount : request.Scan.Mounts)
    {
        mounts.push_back({{"virtualPrefix", mount.VirtualPrefix},
                          {"physicalRoot", path(mount.PhysicalRoot)},
                          {"owner", mount.Owner}});
    }
    return {
        {"version", 1},
        {"engineRoot", path(request.EngineRoot)},
        {"projectRoot", path(request.ProjectRoot)},
        {"buildRoot", path(request.BuildRoot)},
        {"destination", path(request.Destination)},
        {"target", request.Settings.Target},
        {"mounts", std::move(mounts)},
        {"owners",
         Json::array({Json{{"domain", "Project"}, {"id", "game"}}, Json{{"domain", "Engine"}, {"id", "engine"}}})},
        {"initialMappings", Json::array({Json{{"id", FormatAssetId(kMapping.Asset)}, {"priority", 0}}})},
        {"cook",
         {{"roots", {FormatAssetId(kWorld.Asset)}},
          {"alwaysCookDirectories", Json::array()},
          {"alwaysCookTags", Json::array()},
          {"excludeDirectories", Json::array()},
          {"excludeTags", Json::array()},
          {"plugins", Json::array()},
          {"defaults", Json::array()}}},
        {"cache", {{"mode", "readWrite"}}},
        {"tools", Json::object()},
    };
}

struct CommandResult
{
    std::string Status;
    std::string Output;
    std::string Error;
};

[[nodiscard]] CommandResult RunCommand(const fs::path& root, const Json& request,
                                       std::string_view command = "cook-builtin",
                                       std::span<const std::string_view> options = {})
{
    const auto document = root / fs::path(u8"请求 空格.json");
    const auto encode = [](const fs::path& file) { return plugin::PathToUtf8(file, true); };
    const auto output = root / "stdout";
    const auto diagnostic = root / "stderr";
    const auto status = root / "status";
    const auto script = root / "launch.cmake";
    WriteAssetFixture(document, request.dump());
    std::string optionText;
    for (const auto option : options)
    {
        optionText += " [==[";
        optionText += option;
        optionText += "]==]";
    }
    WriteAssetFixture(script, "execute_process(COMMAND [==[" + std::string(PANGU_COOK_EXE) + "]==] " +
                                  std::string(command) + " --request [==[" + encode(document) + "]==]" + optionText +
                                  " OUTPUT_FILE [==[" + encode(output) + "]==] ERROR_FILE [==[" + encode(diagnostic) +
                                  "]==] RESULT_VARIABLE result)\nfile(WRITE [==[" + encode(status) +
                                  "]==] \""
                                  "$"
                                  "{result}\")\n");
    EXPECT_EQ(RunCMakeScript(script), 0);
    return {.Status = ReadCookFile(status), .Output = ReadCookFile(output), .Error = ReadCookFile(diagnostic)};
}

#ifndef PANGU_FORGE_FIXTURE_ROOT
TEST_F(BuiltinCook, Command)
{
    CookWorkspace workspace(TestRoot() / fs::path(u8"资产 测试"));
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto request = workspace.Request();
    AssetTree before;
    CaptureAssetTree(request.ProjectRoot, before);
    CookReceipt directFiles;
    const auto directReport = RunCook(request, directFiles);
    ASSERT_TRUE(directReport) << Explain(directReport.error());
    auto json = RequestJson(request);
    const auto first = RunCommand(workspace.Work(), json);
    ASSERT_EQ(first.Status, "0") << first.Error;
    const auto cli = Json::parse(first.Output, nullptr, false);
    ASSERT_TRUE(cli.is_object());
    ASSERT_TRUE(cli.contains("chunkHashes"));
    std::map<std::string, std::string> hashes;
    for (const auto& [member, hash] : directReport->ChunkHashes)
    {
        hashes.emplace(member, hash.ToHex());
    }
    EXPECT_EQ(cli.at("chunkHashes"), Json(hashes));
    EXPECT_EQ(cli.at("inputManifestHash"), directReport->InputManifestHash.ToHex());
    const auto candidate = cli.at("candidate").get<std::string>();
    EXPECT_TRUE(fs::is_directory(fs::path(std::u8string(candidate.begin(), candidate.end()))));
    const auto second = RunCommand(workspace.Work(), json);
    ASSERT_EQ(second.Status, "0") << second.Error;
    const auto warm = Json::parse(second.Output, nullptr, false);
    ASSERT_TRUE(warm.is_object());
    EXPECT_NE(warm.at("candidate"), cli.at("candidate"));
    EXPECT_TRUE(warm.at("encoded").empty());
    EXPECT_EQ(warm.at("converterStarts"), 0);
    EXPECT_EQ(warm.at("chunkHashes"), cli.at("chunkHashes"));
    AssetTree after;
    CaptureAssetTree(request.ProjectRoot, after);
    EXPECT_EQ(before, after);

    json["version"] = 2;
    const auto unknown = RunCommand(workspace.Work(), json);
    EXPECT_NE(unknown.Status, "0");
    EXPECT_TRUE(unknown.Output.empty());
    EXPECT_TRUE(unknown.Error.contains("/version"));
    json["version"] = 1;
    json.erase("owners");
    const auto missing = RunCommand(workspace.Work(), json);
    EXPECT_NE(missing.Status, "0");
    EXPECT_TRUE(missing.Output.empty());
    EXPECT_TRUE(missing.Error.contains("/owners"));

    json = RequestJson(request);
    json.at("target") = "Andriod";
    const auto unknownTarget = RunCommand(workspace.Work(), json);
    EXPECT_NE(unknownTarget.Status, "0");
    EXPECT_TRUE(unknownTarget.Output.empty());
    EXPECT_TRUE(unknownTarget.Error.contains("/target"));
    auto invalidRequest = request;
    invalidRequest.Settings.Target = "Andriod";
    invalidRequest.Scan.Analysis.Target = "Andriod";
    CookReceipt invalidFiles;
    EXPECT_FALSE(RunCook(invalidRequest, invalidFiles));
    EXPECT_EQ(invalidFiles.Accepts, 0U);

    json = RequestJson(request);
    const auto forbidden = workspace.Assets() / "forbidden";
    json["destination"] = plugin::PathToUtf8(forbidden, true);
    const auto overlaps = RunCommand(workspace.Work(), json);
    EXPECT_NE(overlaps.Status, "0");
    EXPECT_TRUE(overlaps.Output.empty());
    EXPECT_FALSE(fs::exists(forbidden));
}

TEST_F(BuiltinCook, MappingPriority)
{
    CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = workspace.Request();
    CookReceipt baselineFiles;
    const auto baseline = RunCook(request, baselineFiles);
    ASSERT_TRUE(baseline) << Explain(baseline.error());
    auto mappings = kMappings;
    mappings.front().Priority = 10;
    request.Scan.Analysis.InitialMappings = mappings;
    CookReceipt changedFiles;
    const auto changed = RunCook(request, changedFiles);
    ASSERT_TRUE(changed) << Explain(changed.error());
    const std::set<CookTaskId> indexOnly{{"Input/Index.json", "input-index"}};
    EXPECT_EQ(changed->Encoded, indexOnly);
    EXPECT_EQ(changed->ConverterStarts, 0U);
    EXPECT_EQ(changed->TaskHits, baseline->TaskKeys.size() - 1U);
    request.Cache.Mode = ddc::CacheMode::kDisabled;
    CookReceipt uncachedFiles;
    const auto uncached = RunCook(request, uncachedFiles);
    ASSERT_TRUE(uncached) << Explain(uncached.error());
    ExpectParity(*uncached, uncachedFiles, *changed, changedFiles);
}

TEST_F(BuiltinCook, WriteRoots)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = workspace.Request();
    request.Scan.Cache.Directory = request.BuildRoot / "AssetDatabase";
    const auto checkOverlap = [&](const fs::path& destination)
    {
        request.Destination = destination;
        CookReceipt files;
        const auto result = RunCook(request, files);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().Stage, ddc::ErrorStage::kResolveDomain);
        EXPECT_EQ(files.Accepts, 0U);
    };
    ASSERT_NO_FATAL_FAILURE(checkOverlap(request.Scan.Cache.Directory));
    ASSERT_NO_FATAL_FAILURE(checkOverlap(request.Scan.Cache.Directory / "nested"));
    ASSERT_NO_FATAL_FAILURE(checkOverlap(request.BuildRoot / "unused" / ".." / "AssetDatabase" / ""));
    ASSERT_NO_FATAL_FAILURE(checkOverlap(request.BuildRoot));
    ASSERT_NO_FATAL_FAILURE(checkOverlap(request.BuildRoot / "DerivedDataCache" / "NativeProject"));
    ASSERT_NO_FATAL_FAILURE(checkOverlap(request.BuildRoot / "unused" / ".." / "DerivedDataCache" / "candidate"));
    EXPECT_FALSE(fs::exists(request.BuildRoot));

    const auto physical = request.BuildRoot / "DerivedDataCache";
    const auto alias = workspace.Work() / "cache-alias";
    std::error_code error;
    fs::create_directories(physical, error);
    ASSERT_FALSE(error);
    fs::create_directory_symlink(physical, alias, error);
    if (!error)
    {
        ASSERT_NO_FATAL_FAILURE(checkOverlap(alias / "candidate"));
    }

    request.Destination = request.BuildRoot / "Candidates";
    CookReceipt files;
    const auto cooked = RunCook(request, files);
    ASSERT_TRUE(cooked) << Explain(cooked.error());
    EXPECT_EQ(files.Accepts, 1U);
    EXPECT_TRUE(fs::is_directory(request.Scan.Cache.Directory));
    EXPECT_TRUE(fs::is_directory(physical));
}

#ifdef __APPLE__
TEST_F(BuiltinCook, MacVolumeNameRules)
{
    const fs::path composed(u8"\u00c9vidence");
    const fs::path decomposed(u8"E\u0301vidence");
    const fs::path lowercase(u8"\u00e9vidence");
    for (const auto normalizationInsensitive : {"apfs", "hfs"})
    {
        EXPECT_TRUE(detail::EqualMacVolumeName(composed, decomposed, normalizationInsensitive, true));
        EXPECT_FALSE(detail::EqualMacVolumeName(composed, lowercase, normalizationInsensitive, true));
        EXPECT_TRUE(detail::EqualMacVolumeName(composed, lowercase, normalizationInsensitive, false));
    }
    for (const auto networkVolume : {"smbfs", "nfs"})
    {
        SCOPED_TRACE(networkVolume);
        const fs::path lowercaseDecomposed(u8"e\u0301vidence");
        EXPECT_TRUE(detail::EqualMacVolumeName(composed, decomposed, networkVolume, true));
        EXPECT_TRUE(detail::EqualMacVolumeName(composed, decomposed, networkVolume, false));
        EXPECT_FALSE(detail::EqualMacVolumeName(composed, lowercaseDecomposed, networkVolume, true));
        EXPECT_TRUE(detail::EqualMacVolumeName(composed, lowercaseDecomposed, networkVolume, false));
        EXPECT_FALSE(detail::EqualMacVolumeName(composed, "Different", networkVolume, false));
    }
    for (const auto normalizationSensitive : {"exfat", ""})
    {
        EXPECT_FALSE(detail::EqualMacVolumeName(composed, decomposed, normalizationSensitive, true));
        EXPECT_FALSE(detail::EqualMacVolumeName(composed, decomposed, normalizationSensitive, false));
        EXPECT_FALSE(detail::EqualMacVolumeName(composed, lowercase, normalizationSensitive, true));
        EXPECT_TRUE(detail::EqualMacVolumeName(composed, lowercase, normalizationSensitive, false));
    }
}

TEST_F(BuiltinCook, MacVolumeWriteRoots)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto checkSpelling = [&](const fs::path& name, const fs::path& alternate)
    {
        const auto probe = workspace.Work() / name;
        std::error_code error;
        ASSERT_TRUE(fs::create_directory(probe, error));
        ASSERT_FALSE(error);
        const bool aliases = fs::exists(workspace.Work() / alternate, error);
        ASSERT_FALSE(error);

        auto request = workspace.Request();
        request.BuildRoot /= name;
        request.Scan.Cache.Directory = request.BuildRoot / name;
        request.Destination = request.BuildRoot / alternate / "candidate";
        ASSERT_FALSE(fs::exists(request.BuildRoot, error));
        ASSERT_FALSE(error);
        CookReceipt files;
        const auto result = RunCook(request, files);
        if (aliases)
        {
            ASSERT_FALSE(result);
            EXPECT_EQ(result.error().Stage, ddc::ErrorStage::kResolveDomain);
            EXPECT_EQ(files.Accepts, 0U);
            EXPECT_FALSE(fs::exists(request.BuildRoot));
        }
        else
        {
            ASSERT_TRUE(result) << Explain(result.error());
            EXPECT_EQ(files.Accepts, 1U);
        }
    };
    ASSERT_NO_FATAL_FAILURE(checkSpelling("AssetDatabase", "assetdatabase"));
    ASSERT_NO_FATAL_FAILURE(checkSpelling(fs::path(u8"\u00c9vidence"), fs::path(u8"E\u0301vidence")));
    ASSERT_NO_FATAL_FAILURE(checkSpelling(fs::path(u8"\u00d6wner"), fs::path(u8"o\u0308wner")));
}
#endif
#endif
#endif

#ifdef PANGU_FORGE_FIXTURE_ROOT
constexpr std::string_view kWallFile = "Meshes/wall.gltf";
constexpr std::string_view kBrickFile = "Textures/brick.png";
constexpr std::string_view kTileFile = "Textures/tile.png";
constexpr std::string_view kTileMaterial = "Materials/tile.material";
constexpr std::string_view kPresetFile = "Textures/defaults.importpreset";

[[nodiscard]] fs::path PatchPath()
{
    return fs::path{PANGU_FORGE_FIXTURE_ROOT} /
           "Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch";
}

void PrepareOrigin(const CookWorkspace& workspace)
{
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    ASSERT_NO_FATAL_FAILURE(asset_tools::test::WriteOriginFixture(workspace.Assets()));
    auto scene = Json::parse(asset_tools::test::kOriginScene, nullptr, false);
    ASSERT_TRUE(scene.is_object());
    auto first = scene.at("placements").front();
    first["id"] = "00000000000000000000000000001010";
    scene.at("placements").insert(scene.at("placements").cbegin(), first);
    workspace.Write("Scenes/origin.scene", scene.dump());

    const auto origin = fs::path{PANGU_FORGE_FIXTURE_ROOT} / "Projects/OriginGame/Assets";
    for (const auto* file : {"Textures/brick.png", "Textures/tile.png", "Meshes/wall.gltf", "Meshes/wall-data.bin",
                             "Meshes/right-panel.gltf"})
    {
        workspace.Write(file, ReadCookFile(origin / file));
    }
    workspace.Write(
        "Meshes/right-panel.gltf.meta",
        R"({"version":1,"asset":"00000000000000000000000000004001","importer":"StaticMesh","settings":{}})");
    workspace.Write("Textures/brick.png.meta",
                    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture",
                        "preset":"00000000000000000000000000007001","settings":{"maxSize":4096}})");
    workspace.Write(kPresetFile, asset_tools::test::kPreset);
}

[[nodiscard]] Json StageForgeRequest(const CookWorkspace& workspace, std::string_view projectId)
{
    WriteAssetFixture(workspace.Work() / "Game/Project.toml",
                      "[project]\nname = 'ForgeFixture'\nid = '" + std::string(projectId) + "'\n");

    auto request = RequestJson(workspace.Request());
    request.at("cache").at("mode") = "disabled";
    request.at("cook").at("roots") = {FormatAssetId(kWall.Asset), FormatAssetId(kBrick.Asset)};
    request.at("initialMappings") = Json::array();
    request.at("tools") = {
        {"assetTool", PANGU_RENDER_ASSET_TOOL},
        {"converter", PANGU_FORGE_CONVERTER},
        {"patch", plugin::PathToUtf8(PatchPath(), true)},
    };
    request.emplace("projectId", projectId);
    request.emplace("targetId", Json{{"platform", "Windows"}, {"architecture", "x64"}, {"configuration", "Debug"}});
    request.emplace("layout", "bundle");
    request.emplace("strategy", "shipping");
    request.emplace("workRoot", "Build/Stage");
    request.emplace("exportedTags", Json::array());
    request.emplace("raw", Json::array());
    request.emplace("supportFiles", Json::array());
    request.emplace(
        "window",
        Json{{"title", "Forge Stage"}, {"width", 640}, {"height", 480}, {"mode", "Windowed"}, {"resizable", true}});
    return request;
}

TEST_F(BuiltinCook, StageForgeReceipt)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(workspace));
    constexpr std::string_view kProjectId = "a7820e5409314f2b92de6f077a2e18c3";
    constexpr std::string_view kBatch = "a7820e5409314f2b92de6f077a2e18c4";
    const auto request = StageForgeRequest(workspace, kProjectId);
    const std::array<std::string_view, 2> options{"--batch", kBatch};
    const auto staged = RunCommand(workspace.Work(), request, "stage-assets", options);
    ASSERT_EQ(staged.Status, "0") << staged.Error;
    const auto receipt = Json::parse(staged.Output, nullptr, false);
    ASSERT_TRUE(receipt.is_object()) << staged.Output;
    EXPECT_EQ(receipt.at("batch").get<std::string>(), kBatch);
    EXPECT_EQ(receipt.at("projectId").get<std::string>(), kProjectId);

    const auto descriptor = Json::parse(
        ReadCookFile(workspace.Work() / "Build/Stage/Batches" / kBatch / "deployment.json"), nullptr, false);
    ASSERT_TRUE(descriptor.is_object());
    std::set<std::string> sources;
    for (const auto& member : descriptor.at("members"))
    {
        if (member.at("category") == "product")
        {
            sources.insert(member.at("source").get<std::string>());
        }
    }
    EXPECT_EQ(sources, (std::set<std::string>{"/Game/meshes/wall.gltf", "/Game/textures/brick.png"}));
}

TEST_F(BuiltinCook, StageRejectsForgeSupportSources)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(workspace));
    auto request = StageForgeRequest(workspace, "a7820e5409314f2b92de6f077a2e18c3");
    unsigned round{};
    for (const std::string_view name : {"assetTool", "converter", "patch"})
    {
        SCOPED_TRACE(name);
        const auto batch = "abcdef1234567890000000000000000" + std::to_string(++round);
        request.at("supportFiles") = Json::array({
            {{"source", request.at("tools").at(name)}, {"path", "legal.conf"}, {"role", "config"}},
        });
        const std::array<std::string_view, 2> options{"--batch", batch};
        const auto staged = RunCommand(workspace.Work(), request, "stage-assets", options);
        EXPECT_NE(staged.Status, "0");
        EXPECT_TRUE(staged.Output.empty());
        EXPECT_TRUE(staged.Error.contains("受管输入")) << staged.Error;
    }
}

[[nodiscard]] ddc::Result<ForgeTools> Forge(const fs::path& patch = PatchPath())
{
    return LoadForgeTools(PANGU_RENDER_ASSET_TOOL, PANGU_FORGE_CONVERTER, patch);
}

[[nodiscard]] std::string_view FindMember(const CookReceipt& receipt, ProductId id)
{
    for (const auto& [key, value] : receipt.MemberBytes)
    {
        if (std::get<1>(key) == id)
        {
            return value;
        }
    }
    return {};
}

[[nodiscard]] ddc::Result<CookReport> Clean(BuiltinCookRequest request, CookReceipt& files)
{
    request.Cache.Mode = ddc::CacheMode::kDisabled;
    return RunCook(request, files);
}

class CacheStorage
{
public:
    explicit CacheStorage(const BuiltinCookRequest& request)
        : Store(ddc::ResolveDomain({.Type = ddc::DomainType::kNativeProject,
                                    .BuildRoot = request.BuildRoot,
                                    .Checkout = request.ProjectRoot}))
        , Database(request.Scan.Cache.Directory)
    {
        EXPECT_TRUE(Store);
    }

    void RemoveAnalysis() const { RemoveTree(Database); }
    void RemoveRecords() const { RemoveTree(Store->Directory / "Records"); }
    void RemoveDomain() const { RemoveTree(Store->Directory); }
    [[nodiscard]] fs::path IndexLock() const { return StoragePath(Store->Directory / "Locks" / "index"); }

    void RemoveChunk(const ddc::ContentHash& hash) const
    {
        std::error_code error;
        EXPECT_TRUE(fs::remove(StoragePath(Store->Directory / "Content" / hash.ToHex()), error));
        EXPECT_FALSE(error) << error.message();
    }

    [[nodiscard]] ddc::Result<ddc::Cache> Open() const { return ddc::OpenCache(*Store, {}); }

private:
    [[nodiscard]] static fs::path StoragePath(fs::path path)
    {
#ifdef _WIN32
        path.make_preferred();
        return fs::path(LR"(\\?\)" + path.native());
#else
        return path;
#endif
    }

    void RemoveTree(const fs::path& path) const
    {
        const auto root = Store->Directory.parent_path().parent_path().parent_path().parent_path();
        const auto target = path.lexically_relative(root);
        ASSERT_FALSE(target.empty());
        ASSERT_NE(*target.begin(), "..");
        std::error_code error;
        EXPECT_GT(fs::remove_all(StoragePath(path), error), 0U);
        EXPECT_FALSE(error) << error.message();
    }

    ddc::Result<ddc::Domain> Store;
    fs::path Database;
};

TEST_F(BuiltinCook, CleanParity)
{
    CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(workspace));
    const auto forge = Forge();
    ASSERT_TRUE(forge) << Explain(forge.error());
    auto request = workspace.Request();
    request.Forge = *forge;
    CookReceipt filesA;
    const auto cleanA = Clean(request, filesA);
    ASSERT_TRUE(cleanA) << Explain(cleanA.error());
    workspace.ReverseMounts();
    CookReceipt filesB;
    const auto cleanB = Clean(request, filesB);
    ASSERT_TRUE(cleanB) << Explain(cleanB.error());
    EXPECT_EQ(cleanA->TaskKeys, cleanB->TaskKeys);
    ExpectParity(*cleanA, filesA, *cleanB, filesB);
    EXPECT_EQ(cleanA->ConverterStarts, 3U);
    EXPECT_EQ(cleanA->Encoded.size(), 8U);
    EXPECT_FALSE(FindMember(filesA, kWall).empty());
    EXPECT_TRUE(FindMember(filesA, kRight).empty());

    CookReceipt coldFiles;
    const auto cold = RunCook(request, coldFiles);
    ASSERT_TRUE(cold) << Explain(cold.error());
    ExpectParity(*cleanA, filesA, *cold, coldFiles);
    EXPECT_EQ(cold->Encoded, cleanA->Encoded);
    CookReceipt warmFiles;
    const auto warm = RunCook(request, warmFiles);
    ASSERT_TRUE(warm) << Explain(warm.error());
    ExpectParity(*cleanA, filesA, *warm, warmFiles);
    EXPECT_TRUE(warm->Encoded.empty());
    EXPECT_EQ(warm->ConverterStarts, 0U);
    EXPECT_EQ(warm->TaskHits, cold->TaskKeys.size());
}

void ExpectCleanVariant(const BuiltinCookRequest& request, const CookReport& result, const CookReceipt& resultFiles)
{
    CookReceipt cleanFiles;
    const auto clean = Clean(request, cleanFiles);
    ASSERT_TRUE(clean) << Explain(clean.error());
    ExpectParity(*clean, cleanFiles, result, resultFiles);
}

void EditTilePixel(const CookWorkspace& workspace)
{
    auto png = ReadCookFile(workspace.Assets() / kTileFile);
    // OriginGame 的 16×16 RGBA PNG 使用一个未压缩的 zlib 块。
    constexpr std::size_t kChunkTag = 37;
    constexpr std::size_t kPixels = 48;
    constexpr std::size_t kPixelBytes = 16 * (1 + 16 * 4);
    constexpr std::size_t kAdler = kPixels + kPixelBytes;
    constexpr std::size_t kCrc = kAdler + 4;
    ASSERT_EQ(png.size(), 1108U);
    ASSERT_EQ(png.substr(kChunkTag, 11), std::string("IDAT\x78\x01\x01\x10\x04\xEF\xFB", 11));
    png.at(kPixels + 1) = static_cast<char>(0xe0);
    const auto store = [&](std::size_t offset, std::uint32_t value)
    {
        for (const auto shift : {24U, 16U, 8U, 0U})
        {
            png.at(offset++) = static_cast<char>((value >> shift) & 0xffU);
        }
    };
    std::uint32_t a{1};
    std::uint32_t b{};
    for (const unsigned char byte : std::string_view(png).substr(kPixels, kPixelBytes))
    {
        a = (a + byte) % 65521U;
        b = (b + a) % 65521U;
    }
    store(kAdler, (b << 16U) | a);
    std::uint32_t crc = 0xffffffffU;
    for (const unsigned char byte : std::string_view(png).substr(kChunkTag, kCrc - kChunkTag))
    {
        crc ^= byte;
        for (unsigned bit{}; bit < 8; ++bit)
        {
            crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xedb88320U : 0U);
        }
    }
    store(kCrc, ~crc);
    workspace.Write(kTileFile, png);
}

void CheckInvalidation(const CookWorkspace& workspace, const BuiltinCookRequest& request, const CookReceipt& baseline)
{
    const auto path = workspace.Assets() / kTileFile;
    std::error_code error;
    const auto time = fs::last_write_time(path, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(EditTilePixel(workspace));
    fs::last_write_time(path, time, error);
    ASSERT_FALSE(error);
    CookReceipt pixelFiles;
    const auto afterPixelEdit = RunCook(request, pixelFiles);
    ASSERT_TRUE(afterPixelEdit) << Explain(afterPixelEdit.error());
    const std::set<CookTaskId> tileTextureOnly{{"/Game/textures/tile.png", "builtin.texture"}};
    EXPECT_EQ(afterPixelEdit->Encoded, tileTextureOnly);
    EXPECT_EQ(afterPixelEdit->ConverterStarts, 1U);
    EXPECT_NE(FindMember(baseline, kTile), FindMember(pixelFiles, kTile));
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *afterPixelEdit, pixelFiles));

    auto vertices = ReadCookFile(workspace.Assets() / "Meshes/wall-data.bin");
    ASSERT_GT(vertices.size(), 2U);
    vertices.at(2) = static_cast<char>(static_cast<unsigned char>(vertices.at(2)) ^ 0x20U);
    workspace.Write("Meshes/wall-data.bin", vertices);
    CookReceipt meshFiles;
    const auto afterBufferEdit = RunCook(request, meshFiles);
    ASSERT_TRUE(afterBufferEdit) << Explain(afterBufferEdit.error());
    const std::set<CookTaskId> wallOnly{{"/Game/meshes/wall.gltf", "builtin.mesh"}};
    EXPECT_EQ(afterBufferEdit->Encoded, wallOnly);
    EXPECT_EQ(afterBufferEdit->ConverterStarts, 1U);
    const auto wall = FindMember(meshFiles, kWall);
    ASSERT_TRUE(wall.starts_with("GeometryTF"));
    EXPECT_NE(FindMember(baseline, kWall), wall);
    // GeometryTF 首块是 352 字节 Geometry 加按 16 字节对齐的 20 字节 draw。
    ASSERT_GT(wall.size(), 14U);
    const auto block = static_cast<unsigned>(static_cast<unsigned char>(wall.at(10))) |
                       (static_cast<unsigned>(static_cast<unsigned char>(wall.at(11))) << 8U);
    EXPECT_EQ(block, 352U + 64U);
    const auto gltf = Json::parse(ReadCookFile(workspace.Assets() / kWallFile), nullptr, false);
    ASSERT_TRUE(gltf.contains("meshes"));
    EXPECT_EQ(gltf.at("meshes").size(), 2U);
    EXPECT_EQ(gltf.at("meshes").at(0).at("primitives").size() + gltf.at("meshes").at(1).at("primitives").size(), 3U);
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *afterBufferEdit, meshFiles));
}

TEST_F(BuiltinCook, MixedPrimitives)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(workspace));
    const auto source = ReadCookFile(workspace.Assets() / "Meshes/wall-data.bin");
    ASSERT_EQ(source.size(), 144U);
    auto mesh = Json::parse(ReadCookFile(workspace.Assets() / kWallFile), nullptr, false);
    ASSERT_TRUE(mesh.is_object());

    // 将六个顶点的位置与 UV 交错存放，索引单独放入第一个缓冲，避免依赖原始布局。
    std::string vertices;
    for (std::size_t vertex = 0; vertex < 6; ++vertex)
    {
        vertices.append(source, vertex * 12, 12);
        vertices.append(source, 72 + (vertex * 8), 8);
    }
    workspace.Write("Meshes/indices.bin", source.substr(120));
    workspace.Write("Meshes/vertices.bin", vertices);
    mesh.at("buffers") =
        Json::array({{{"uri", "indices.bin"}, {"byteLength", 24}}, {{"uri", "vertices.bin"}, {"byteLength", 120}}});
    mesh.at("bufferViews") =
        Json::array({{{"buffer", 1}, {"byteLength", 120}, {"byteStride", 20}}, {{"buffer", 0}, {"byteLength", 24}}});
    auto& accessors = mesh.at("accessors");
    accessors.at(1).at("bufferView") = 0;
    accessors.at(1).update({{"byteOffset", 12}});
    for (std::size_t index = 2; index < accessors.size(); ++index)
    {
        accessors.at(index).at("bufferView") = 1;
    }
    // 两个三角形图元之间插入线和点。被跳过的图元没有索引或 UV。
    mesh.at("meshes").at(0).at("primitives").at(1) = {{"mode", 1}, {"attributes", {{"POSITION", 0}}}};
    auto& second = mesh.at("meshes").at(1).at("primitives");
    second.insert(second.cbegin(), Json{{"mode", 0}, {"attributes", {{"POSITION", 0}}}});
    workspace.Write(kWallFile, mesh.dump());

    const auto tools = Forge();
    ASSERT_TRUE(tools) << Explain(tools.error());
    constexpr std::array kRoots{kWall};
    auto request = workspace.Request();
    request.Selection.Roots = kRoots;
    request.Forge = *tools;
    CookReceipt files;
    const auto report = Clean(request, files);
    ASSERT_TRUE(report) << Explain(report.error());
    const auto geometry = FindMember(files, kWall);
    ASSERT_TRUE(geometry.starts_with("GeometryTF"));

    // Forge v1.63 的 Geometry 占 352 字节，两个 20 字节的 draw 参数整体按 16 字节对齐。
    static_assert(std::endian::native == std::endian::little);
    constexpr std::array<std::uint32_t, 10> kDraws{3, 1, 0, 0, 0, 6, 1, 3, 0, 0};
    constexpr std::array<std::uint16_t, 9> kIndices{0, 1, 2, 7, 10, 9, 9, 10, 11};
    // 原始 UV 中 0、0.5、1 分别对应 half 的 0、0x3800、0x3c00。
    constexpr std::array<std::uint16_t, 12> kUv{0, 0x3c00, 0x3800, 0x3c00, 0, 0, 0x3800, 0, 0x3c00, 0x3c00, 0x3c00, 0};
    constexpr std::size_t kPositions = 72;
    constexpr auto kPayload = sizeof(kIndices) + (2 * (kPositions + sizeof(kUv)));
    ASSERT_GE(geometry.size(), 14 + 352 + 48 + kPayload);
    const auto word = [&](std::size_t offset)
    {
        std::uint32_t value{};
        std::memcpy(&value, geometry.substr(offset).data(), sizeof(value));
        return value;
    };
    EXPECT_EQ(word(10), 352U + 48U);
    // 布局字的高 22 位记录绘制次数。
    EXPECT_EQ(word(14 + 196) >> 10U, 2U);
    const auto checkValues =
        []<typename T, std::size_t Size>(std::string_view bytes, const std::array<T, Size>& expected)
    {
        std::array<T, Size> actual{};
        ASSERT_GE(bytes.size(), sizeof(actual));
        std::memcpy(actual.data(), std::span(bytes).first(sizeof(actual)).data(), sizeof(actual));
        EXPECT_EQ(actual, expected);
    };
    checkValues(geometry.substr(14 + 352), kDraws);
    auto payload = geometry.substr(geometry.size() - kPayload);
    checkValues(payload, kIndices);
    payload.remove_prefix(sizeof(kIndices));
    for (int draw = 0; draw < 2; ++draw)
    {
        EXPECT_EQ(payload.substr(0, kPositions), source.substr(0, kPositions)) << draw;
        payload.remove_prefix(kPositions);
    }
    for (int draw = 0; draw < 2; ++draw)
    {
        SCOPED_TRACE(draw);
        checkValues(payload, kUv);
        payload.remove_prefix(sizeof(kUv));
    }
}

TEST_F(BuiltinCook, Invalidation)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(PrepareOrigin(workspace));
    const auto tools = Forge();
    ASSERT_TRUE(tools) << Explain(tools.error());
    auto request = workspace.Request();
    request.Forge = *tools;
    CookReceipt files;
    const auto baseline = RunCook(request, files);
    ASSERT_TRUE(baseline) << Explain(baseline.error());
    ASSERT_NO_FATAL_FAILURE(CheckInvalidation(workspace, request, files));
}

void CheckMove(const CookWorkspace& workspace, const BuiltinCookRequest& request, const CookReceipt& baseline)
{
    std::error_code error;
    fs::rename(workspace.Assets() / kBrickFile, workspace.Assets() / "Textures/moved.png", error);
    ASSERT_FALSE(error);
    fs::rename(workspace.Assets() / "Textures/brick.png.meta", workspace.Assets() / "Textures/moved.png.meta", error);
    ASSERT_FALSE(error);
    const auto scene = ReadCookFile(workspace.Assets() / "Scenes/origin.scene");
    workspace.Write("Scenes/origin.scene",
                    ReplaceFixtureValue(scene, R"("nodes":)", R"("tags":["Search.New"],"nodes":)"));
    workspace.Write(kPresetFile, ReplaceFixtureValue(asset_tools::test::kPreset, "4096", "1024"));

    AssetTree before;
    AssetTree after;
    CaptureAssetTree(workspace.Assets(), before);
    CookReceipt movedFiles;
    const auto moved = RunCook(request, movedFiles);
    ASSERT_TRUE(moved) << Explain(moved.error());
    EXPECT_TRUE(moved->Encoded.empty());
    EXPECT_EQ(moved->ConverterStarts, 0U);
    EXPECT_EQ(movedFiles.MemberBytes.size(), baseline.MemberBytes.size());
    EXPECT_TRUE(FindMember(movedFiles, kBrick) == FindMember(baseline, kBrick));
    EXPECT_NE(
        movedFiles.MemberBytes.count({{AssetDomain::kProject, "game"}, kBrick, "Textures/Textures/moved.tex", "main"}),
        0U);
    EXPECT_NE(movedFiles.Evidence, baseline.Evidence);
    EXPECT_TRUE(movedFiles.Evidence.contains("/Game/textures/moved.png"));
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *moved, movedFiles));
    CaptureAssetTree(workspace.Assets(), after);
    EXPECT_EQ(before, after);
}

void CheckInvalidSources(const CookWorkspace& workspace, const BuiltinCookRequest& request, const CookReceipt& baseline)
{
    const auto verification = [&](std::string_view hint)
    {
        CookReceipt failedFiles;
        const auto failed = RunCook(request, failedFiles);
        ASSERT_FALSE(failed);
        EXPECT_EQ(failedFiles.Accepts, 0U);
        EXPECT_TRUE(Explain(failed.error()).contains(hint)) << Explain(failed.error());
        const auto clean = Clean(request, failedFiles);
        ASSERT_FALSE(clean);
        EXPECT_EQ(failedFiles.Accepts, 0U);
        EXPECT_TRUE(Explain(clean.error()).contains(hint)) << Explain(clean.error());
    };
    const auto material = ReadCookFile(workspace.Assets() / kTileMaterial);
    const auto meta = ReadCookFile(workspace.Assets() / "Textures/tile.png.meta");
    std::error_code error;
    ASSERT_TRUE(fs::remove(workspace.Assets() / kTileMaterial, error));
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(verification("1020"));
    workspace.Write(kTileMaterial, material);
    ASSERT_TRUE(fs::remove(workspace.Assets() / "Textures/tile.png.meta", error));
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(verification("tile"));
    workspace.Write("Textures/tile.png.meta", "{");
    ASSERT_NO_FATAL_FAILURE(verification("tile"));
    workspace.Write("Textures/tile.png.meta", meta);
    workspace.Write("Textures/duplicate.png", ReadCookFile(workspace.Assets() / kTileFile));
    workspace.Write("Textures/duplicate.png.meta", meta);
    ASSERT_NO_FATAL_FAILURE(verification("duplicate"));
    ASSERT_TRUE(fs::remove(workspace.Assets() / "Textures/duplicate.png.meta", error));
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::remove(workspace.Assets() / "Textures/duplicate.png", error));
    ASSERT_FALSE(error);
    CookReceipt restoredFiles;
    const auto restored = RunCook(request, restoredFiles);
    ASSERT_TRUE(restored) << Explain(restored.error());
    EXPECT_EQ(restoredFiles.MemberBytes, baseline.MemberBytes);
    EXPECT_TRUE(restored->Encoded.empty());
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *restored, restoredFiles));
}

void CheckStorage(const BuiltinCookRequest& request, const CookReport& baseline, const CookReceipt& baselineFiles)
{
    std::stop_source stop;
    auto cancelledRequest = request;
    cancelledRequest.Forge.Stop = stop.get_token();
    ASSERT_TRUE(stop.request_stop());
    CookReceipt cancelledFiles;
    const auto cancelled = RunCook(cancelledRequest, cancelledFiles);
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().Code, ddc::ErrorCode::kValidationUnavailable);
    EXPECT_EQ(cancelledFiles.Accepts, 0U);
    CookReceipt warmFiles;
    const auto warm = RunCook(request, warmFiles);
    ASSERT_TRUE(warm) << Explain(warm.error());
    EXPECT_TRUE(warm->Encoded.empty());
    EXPECT_EQ(warm->ConverterStarts, 0U);
    EXPECT_EQ(warm->TaskHits, baseline.TaskKeys.size());
    ExpectParity(baseline, baselineFiles, *warm, warmFiles);

    const CacheStorage storage(request);
    storage.RemoveAnalysis();
    CookReceipt afterAnalysis;
    const auto afterDatabaseRemoval = RunCook(request, afterAnalysis);
    ASSERT_TRUE(afterDatabaseRemoval) << Explain(afterDatabaseRemoval.error());
    EXPECT_EQ(afterDatabaseRemoval->AnalysisCache.Read, AssetCacheRead::kMissing);
    EXPECT_TRUE(afterDatabaseRemoval->Encoded.empty());
    ExpectParity(baseline, baselineFiles, *afterDatabaseRemoval, afterAnalysis);

    storage.RemoveRecords();
    CookReceipt afterRecords;
    const auto afterRecordsRemoval = RunCook(request, afterRecords);
    ASSERT_TRUE(afterRecordsRemoval) << Explain(afterRecordsRemoval.error());
    EXPECT_EQ(afterRecordsRemoval->Encoded, baseline.Encoded);
    EXPECT_EQ(afterRecordsRemoval->CasBytesWritten, 0U);
    EXPECT_GT(afterRecordsRemoval->CasBytesReused, 0U);
    ExpectParity(baseline, baselineFiles, *afterRecordsRemoval, afterRecords);

    storage.RemoveDomain();
    CookReceipt afterDomain;
    const auto cold = RunCook(request, afterDomain);
    ASSERT_TRUE(cold) << Explain(cold.error());
    EXPECT_EQ(cold->Encoded, baseline.Encoded);
    EXPECT_GT(cold->CasBytesWritten, 0U);
    ExpectParity(baseline, baselineFiles, *cold, afterDomain);
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *cold, afterDomain));
}

void CheckDegradation(BuiltinCookRequest request, const CookReport& baseline, const CookReceipt& baselineFiles)
{
    fs::path accepted;
    fs::path manifest;
    request.RetainCandidate = true;
    const auto previous = CookBuiltin(request,
                                      [&](const Candidate& candidate) -> ddc::Result<void>
                                      {
                                          accepted = candidate.Directory();
                                          manifest = candidate.InputManifest();
                                          return candidate.Verify();
                                      });
    ASSERT_TRUE(previous) << Explain(previous.error());
    EXPECT_TRUE(previous->Encoded.empty());
    request.RetainCandidate = false;
    const CacheStorage storage(request);
    // 用目录替换锁节点，使各宿主都在打开索引锁时报告实际 I/O 错误。
    const auto index = storage.IndexLock();
    std::error_code error;
    ASSERT_TRUE(fs::remove(index, error)) << error.message();
    ASSERT_TRUE(fs::create_directory(index, error)) << error.message();
    CookReceipt unprotectedFiles;
    const auto unprotected = RunCook(request, unprotectedFiles);
    ASSERT_TRUE(unprotected) << Explain(unprotected.error());
    EXPECT_EQ(unprotectedFiles.Accepts, 1U);
    EXPECT_EQ(unprotected->CasBytesWritten, 0U);
    EXPECT_EQ(unprotected->TaskHits, 0U);
    EXPECT_EQ(unprotected->CacheDegradations, baseline.TaskKeys.size() + 1U);
    EXPECT_FALSE(unprotected->ProjectDomainOccupiedBytes);
    EXPECT_FALSE(unprotected->UniqueObjects);
    ASSERT_TRUE(unprotected->ProjectInventoryFailure);
    EXPECT_EQ(unprotected->ProjectInventoryFailure->Path.filename(), "index");
    ExpectParity(baseline, baselineFiles, *unprotected, unprotectedFiles);

    storage.RemoveDomain();
    request.Cache.Mode = ddc::CacheMode::kReadOnly;
    CookReceipt readOnlyFiles;
    const auto readOnly = RunCook(request, readOnlyFiles);
    ASSERT_TRUE(readOnly) << Explain(readOnly.error());
    EXPECT_EQ(readOnly->Encoded, baseline.Encoded);
    EXPECT_EQ(readOnly->CasBytesWritten, 0U);
    EXPECT_EQ(readOnly->CacheDegradations, baseline.TaskKeys.size());
    ExpectParity(baseline, baselineFiles, *readOnly, readOnlyFiles);
    request.Cache.Mode = ddc::CacheMode::kReadWrite;
    request.Cache.MinFreeBytes = std::numeric_limits<std::uint64_t>::max();
    CookReceipt lowFiles;
    const auto low = RunCook(request, lowFiles);
    ASSERT_TRUE(low) << Explain(low.error());
    EXPECT_EQ(low->Encoded, baseline.Encoded);
    EXPECT_EQ(low->CasBytesWritten, 0U);
    EXPECT_EQ(low->CacheDegradations, baseline.TaskKeys.size());
    ExpectParity(baseline, baselineFiles, *low, lowFiles);

    request.Cache.MinFreeBytes = 0;
    std::size_t failures{};
    fs::path rejected;
    const auto failed = CookBuiltin(
        request,
        [&](const Candidate& candidate) -> ddc::Result<void>
        {
            ++failures;
            rejected = candidate.Directory();
            return std::unexpected(ddc::Error{.Stage = ddc::ErrorStage::kValidate, .Reason = "fixture sink failure"});
        });
    ASSERT_FALSE(failed);
    EXPECT_EQ(failures, 1U);
    EXPECT_FALSE(fs::exists(rejected));
    EXPECT_TRUE(fs::is_directory(accepted));
    EXPECT_EQ(ReadCookFile(manifest), baselineFiles.Evidence);
    CookReceipt retryFiles;
    const auto retryAfterSinkFailure = RunCook(request, retryFiles);
    ASSERT_TRUE(retryAfterSinkFailure) << Explain(retryAfterSinkFailure.error());
    EXPECT_TRUE(retryAfterSinkFailure->Encoded.empty());
    ExpectParity(baseline, baselineFiles, *retryAfterSinkFailure, retryFiles);
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *retryAfterSinkFailure, retryFiles));
}

void CheckTargetAndTools(const CookWorkspace& workspace, const ForgeTools& tools, const CookReport& desktop,
                         const CookReceipt& desktopFiles)
{
    auto request = workspace.Request("Android");
    request.Forge = tools;
    CookReceipt mobileFiles;
    const auto mobile = RunCook(request, mobileFiles);
    ASSERT_TRUE(mobile) << Explain(mobile.error());
    const std::set<CookTaskId> textures{{"/Game/textures/brick.png", "builtin.texture"},
                                        {"/Game/textures/tile.png", "builtin.texture"}};
    EXPECT_EQ(mobile->Encoded, textures);
    EXPECT_TRUE(FindMember(desktopFiles, kTile).starts_with("DDS "));
    EXPECT_TRUE(FindMember(mobileFiles, kTile).starts_with("\xABKTX"));
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *mobile, mobileFiles));
    request.Forge = {};
    CookReceipt missingFiles;
    const auto missing = RunCook(request, missingFiles);
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().Reason.contains("Forge"));
    EXPECT_EQ(missingFiles.Accepts, 0U);

    request.Selection.Roots = {};
    CookReceipt inputOnlyFiles;
    const auto inputOnly = RunCook(request, inputOnlyFiles);
    ASSERT_TRUE(inputOnly) << Explain(inputOnly.error());
    EXPECT_EQ(inputOnly->ConverterStarts, 0U);
    EXPECT_EQ(inputOnly->TaskKeys.size(), 2U);
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *inputOnly, inputOnlyFiles));

    request = workspace.Request();
    const auto patch = workspace.Work() / "forge.patch";
    WriteAssetFixture(patch, ReadCookFile(PatchPath()) + "\n");
    const auto changedTools = Forge(patch);
    ASSERT_TRUE(changedTools) << Explain(changedTools.error());
    request.Forge = *changedTools;
    CookReceipt changedToolFiles;
    const auto changedTool = RunCook(request, changedToolFiles);
    ASSERT_TRUE(changedTool) << Explain(changedTool.error());
    EXPECT_EQ(changedTool->ConverterStarts, 3U);
    EXPECT_EQ(changedTool->CasBytesWritten, 0U);
    EXPECT_EQ(changedTool->ChunkHashes, desktop.ChunkHashes);
    EXPECT_NE(changedTool->InputManifestHash, desktop.InputManifestHash);
    ASSERT_NO_FATAL_FAILURE(ExpectCleanVariant(request, *changedTool, changedToolFiles));
}

void CheckConflict(const CookWorkspace& workspace, const BuiltinCookRequest& request, const CookReport& baseline,
                   const CookReceipt& baselineFiles)
{
    const CacheStorage storage(request);
    storage.RemoveRecords();
    auto cache = storage.Open();
    ASSERT_TRUE(cache) << Explain(cache.error());
    const CookTaskId tile{"/Game/textures/tile.png", "builtin.texture"};
    const auto& chunks = baseline.TaskChunks.at(tile);
    ASSERT_EQ(chunks.size(), 1U);
    const auto& name = chunks.begin()->first;
    const auto key = baseline.TaskKeys.at(tile);
    const ddc::ValueSpec spec{.Name = name, .Format = "dds", .Version = 1};
    const auto alternate = FindMember(baselineFiles, kBrick);
    ASSERT_FALSE(alternate.empty());
    ASSERT_NE(alternate, FindMember(baselineFiles, kTile));
    {
        const auto seed =
            cache->GetOrBuild({.Key = key, .ExpectedValues = {spec}}, [&]() -> ddc::Result<std::vector<ddc::Value>>
                              { return std::vector<ddc::Value>{{.Spec = spec, .Data = Bytes(alternate)}}; });
        ASSERT_TRUE(seed) << Explain(seed.error());
        EXPECT_EQ(seed->Status(), ddc::Outcome::kBuilt);
    }

    CookReceipt changedFiles;
    const auto changed = RunCook(request, changedFiles);
    ASSERT_TRUE(changed) << Explain(changed.error());
    EXPECT_EQ(FindMember(changedFiles, kTile), alternate);
    CookReceipt cleanFiles;
    const auto clean = Clean(request, cleanFiles);
    ASSERT_TRUE(clean) << Explain(clean.error());
    ExpectParity(baseline, baselineFiles, *clean, cleanFiles);
    auto disabled = request;
    disabled.Cache.Mode = ddc::CacheMode::kDisabled;
    std::size_t edited{};
    CookReceipt secondCleanFiles;
    const auto secondClean = RunCook(disabled, secondCleanFiles,
                                     [&](const CookTaskId& task, ddc::Value& value)
                                     {
                                         if (task == tile)
                                         {
                                             ++edited;
                                             EXPECT_EQ(value.Spec, spec);
                                             value.Data = Bytes(alternate);
                                         }
                                     });
    ASSERT_TRUE(secondClean) << Explain(secondClean.error());
    EXPECT_EQ(edited, 1U);
    EXPECT_EQ(secondCleanFiles.Accepts, 1U);
    EXPECT_EQ(secondClean->TaskKeys, clean->TaskKeys);
    EXPECT_EQ(secondClean->Encoded, clean->Encoded);
    EXPECT_EQ(secondClean->TaskHits, 0U);
    EXPECT_EQ(secondClean->ConverterStarts, clean->ConverterStarts);
    EXPECT_EQ(FindMember(secondCleanFiles, kTile), alternate);
    const auto cleanDiff = FirstCookDifference(*clean, *secondClean);
    ASSERT_TRUE(cleanDiff);
    EXPECT_EQ(cleanDiff->Task, tile);
    EXPECT_EQ(cleanDiff->Key, key);
    EXPECT_EQ(cleanDiff->Value, name);

    const auto diff = FirstCookDifference(*clean, *changed);
    ASSERT_TRUE(diff);
    EXPECT_EQ(diff->Task, tile);
    EXPECT_EQ(diff->Key, key);
    EXPECT_EQ(diff->Value, name);

    auto verify = workspace.Request();
    verify.Forge = request.Forge;
    verify.Cache.Mode = ddc::CacheMode::kVerify;
    CookReceipt rejected;
    const auto result = RunCook(verify, rejected);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().Code, ddc::ErrorCode::kConflict);
    EXPECT_EQ(result.error().Key, key.ToHex());
    EXPECT_TRUE(result.error().Reason.contains(tile.Generator));
    EXPECT_TRUE(result.error().Reason.contains(name));
    EXPECT_EQ(rejected.Accepts, 0U);
}

void CheckMultiValue(const CookWorkspace& workspace, const BuiltinCookRequest& request, const CookReport& baseline,
                     const CookReceipt& baselineFiles)
{
    constexpr ProductId kPart1{.Asset = {.Low = 0x4040}, .SubId = 1};
    constexpr ProductId kPart2{.Asset = {.Low = 0x4040}, .SubId = 2};
    constexpr ProductId kPart3{.Asset = {.Low = 0x4040}, .SubId = 3};
    constexpr ProductId kPart4{.Asset = {.Low = 0x4040}, .SubId = 4};
    constexpr std::array kRoots{kPart1, kPart3};
    constexpr std::array kNewRoots{kPart3, kPart1, kPart4};
    constexpr std::array kMissing{kPart2};
    constexpr std::array kImporters{asset_tools::test::kFixtureMesh};
    constexpr std::array kSourceKeys{
        ImportedSourceProduct{.Key = "one", .Kind = AssetKind::kMesh},
        ImportedSourceProduct{.Key = "three", .Kind = AssetKind::kMesh},
    };
    constexpr std::array kNewSourceKeys{
        ImportedSourceProduct{.Key = "three", .Kind = AssetKind::kMesh},
        ImportedSourceProduct{.Key = "one", .Kind = AssetKind::kMesh},
        ImportedSourceProduct{.Key = "four", .Kind = AssetKind::kMesh},
    };
    const std::array sources{ImportedSourceProducts{.File = "/Game/meshes/parts.gltf", .Products = kSourceKeys}};
    const std::array newSources{ImportedSourceProducts{.File = "/Game/meshes/parts.gltf", .Products = kNewSourceKeys}};
    constexpr std::string_view kMeta = R"({"version":1,"asset":"00000000000000000000000000004040",
        "importer":"FixtureMesh","settings":{},"nextSubId":5,"products":[
        {"subId":1,"kind":"Mesh","sourceKey":"one"},{"subId":3,"kind":"Mesh","sourceKey":"three"}]})";
    constexpr std::string_view kNewMeta = R"({"version":1,"asset":"00000000000000000000000000004040",
        "importer":"FixtureMesh","settings":{},"nextSubId":5,"products":[
        {"subId":3,"kind":"Mesh","sourceKey":"three"},{"subId":1,"kind":"Mesh","sourceKey":"one"},
        {"subId":4,"kind":"Mesh","sourceKey":"four"}]})";
    workspace.Write("Meshes/parts.gltf", ReadCookFile(workspace.Assets() / kWallFile));
    auto partRequest = request;
    partRequest.Scan.Analysis.AdditionalImporters = kImporters;
    partRequest.Selection.Roots = kRoots;
    partRequest.Scan.Analysis.ImportedProducts = sources;
    workspace.Write("Meshes/parts.gltf.meta", kMeta);

    const auto planTasks = [](const BuiltinCookRequest& input) -> asset_tools::Result<std::vector<BuildTask>>
    {
        AssetRegistry registry;
        const auto refreshed = registry.Refresh(input.Scan);
        auto selection = input.Selection;
        selection.Mounts = input.Scan.Mounts;
        selection.Domains = kDomains;
        const auto plan = PlanCook(refreshed, selection);
        if (!plan)
        {
            return std::unexpected(plan.error().Issue);
        }
        return PlanTasks(*plan, input.Settings);
    };
    const auto tasks = planTasks(partRequest);
    ASSERT_TRUE(tasks) << tasks.error().Key << " " << tasks.error().Reason;
    const auto part = [](const BuildTask& task) { return task.Kind == BuildTaskKind::kMesh; };
    const auto task = std::ranges::find_if(*tasks, part);
    ASSERT_NE(task, tasks->end());
    auto description = DescribeTask(*task);
    ASSERT_TRUE(description) << Explain(description.error());
    ASSERT_EQ(description->ExpectedValues.size(), 2U);

    // 独立测试生成器使用真实转换得到的两个不同 GeometryTF 块。
    auto vertices = ReadCookFile(workspace.Assets() / "Meshes/wall-data.bin");
    ASSERT_GT(vertices.size(), 2U);
    const auto original = vertices;
    vertices.at(2) = static_cast<char>(static_cast<unsigned char>(vertices.at(2)) ^ 0x20U);
    workspace.Write("Meshes/wall-data.bin", vertices);
    CookReceipt variantFiles;
    const auto variant = Clean(request, variantFiles);
    ASSERT_TRUE(variant) << Explain(variant.error());
    workspace.Write("Meshes/wall-data.bin", original);
    const auto first = Bytes(FindMember(baselineFiles, kWall));
    const auto second = Bytes(FindMember(variantFiles, kWall));
    ASSERT_FALSE(first.empty());
    ASSERT_FALSE(second.empty());
    ASSERT_NE(first, second);

    const auto generate = [&](const ddc::Request& generated)
    {
        std::vector<ddc::Value> values;
        for (const auto& slot : generated.ExpectedValues)
        {
            values.push_back({.Spec = slot, .Data = slot.Name == "part/one" ? first : second});
        }
        return values;
    };
    const CacheStorage storage(request);
    auto cache = storage.Open();
    ASSERT_TRUE(cache) << Explain(cache.error());
    const auto directDomain = ddc::ResolveDomain(
        {.Type = ddc::DomainType::kNativeProject, .BuildRoot = request.BuildRoot, .Checkout = request.ProjectRoot});
    ASSERT_TRUE(directDomain);
    auto disabled = ddc::OpenCache(*directDomain, {.Mode = ddc::CacheMode::kDisabled});
    ASSERT_TRUE(disabled);
    const auto get = [&](ddc::Cache& store, const ddc::Request& query, std::size_t& calls)
    {
        return store.GetOrBuild(query,
                                [&]() -> ddc::Result<std::vector<ddc::Value>>
                                {
                                    ++calls;
                                    return generate(query);
                                });
    };
    std::size_t calls{};
    {
        const auto initial = get(*cache, *description, calls);
        ASSERT_TRUE(initial);
        EXPECT_EQ(initial->Values().size(), 2U);
    }
    storage.RemoveChunk(ddc::HashBytes(second));
    {
        const auto recovered = get(*cache, *description, calls);
        ASSERT_TRUE(recovered) << Explain(recovered.error());
        const auto bound = BindProducts(*task, *recovered);
        ASSERT_TRUE(bound) << Explain(bound.error());
        ASSERT_EQ(bound->size(), 2U);
        EXPECT_EQ(bound->at(0).Id, kPart1);
        EXPECT_EQ(bound->at(1).Id, kPart3);
        EXPECT_EQ(bound->at(0).Bytes, first);
        EXPECT_EQ(bound->at(1).Bytes, second);
        EXPECT_EQ(calls, 2U);
    }

    workspace.Write("Meshes/parts.gltf.meta", kNewMeta);
    partRequest.Selection.Roots = kNewRoots;
    partRequest.Scan.Analysis.ImportedProducts = newSources;
    const auto reordered = planTasks(partRequest);
    ASSERT_TRUE(reordered) << reordered.error().Reason;
    const auto added = std::ranges::find_if(*reordered, part);
    ASSERT_NE(added, reordered->end());
    const auto next = DescribeTask(*added);
    ASSERT_TRUE(next) << Explain(next.error());
    ASSERT_NE(next->Key, description->Key);
    const auto changed = get(*cache, *next, calls);
    ASSERT_TRUE(changed);
    EXPECT_EQ(calls, 3U);
    const auto clean = get(*disabled, *next, calls);
    ASSERT_TRUE(clean);
    const auto cachedProducts = BindProducts(*added, *changed);
    const auto cleanProducts = BindProducts(*added, *clean);
    ASSERT_TRUE(cachedProducts);
    ASSERT_TRUE(cleanProducts);
    ASSERT_EQ(cachedProducts->size(), 3U);
    const std::array ids{kPart4, kPart1, kPart3};
    for (const auto [index, id] : std::views::enumerate(ids))
    {
        const auto& cached = cachedProducts->at(static_cast<std::size_t>(index));
        const auto& uncached = cleanProducts->at(static_cast<std::size_t>(index));
        EXPECT_EQ(cached.Id, id);
        EXPECT_EQ(cached.Id, uncached.Id);
        EXPECT_EQ(cached.Member, uncached.Member);
        EXPECT_EQ(cached.Bytes, uncached.Bytes);
    }
    partRequest.Selection.Roots = kMissing;
    EXPECT_FALSE(planTasks(partRequest));
    CookReceipt warmFiles;
    const auto unrelated = RunCook(request, warmFiles);
    ASSERT_TRUE(unrelated) << Explain(unrelated.error());
    EXPECT_TRUE(unrelated->Encoded.empty());
    EXPECT_EQ(unrelated->TaskHits, baseline.TaskKeys.size());
    ExpectParity(baseline, baselineFiles, *unrelated, warmFiles);
}

TEST_F(BuiltinCook, RecoveryMatrix)
{
    const auto tools = Forge();
    ASSERT_TRUE(tools) << Explain(tools.error());
    constexpr std::array<std::string_view, 8> kRows{
        "invalidation", "move", "invalid-sources", "storage", "multi-value", "degradation", "conflict", "targets",
    };
    for (const auto row : kRows)
    {
        SCOPED_TRACE(row);
        CookWorkspace workspace(TestRoot() / row);
        ASSERT_NO_FATAL_FAILURE(PrepareOrigin(workspace));
        auto request = workspace.Request();
        request.Forge = *tools;
        CookReceipt baselineFiles;
        const auto baseline = RunCook(request, baselineFiles);
        ASSERT_TRUE(baseline) << Explain(baseline.error());
        if (row == "invalidation")
        {
            ASSERT_NO_FATAL_FAILURE(CheckInvalidation(workspace, request, baselineFiles));
        }
        else if (row == "move")
        {
            ASSERT_NO_FATAL_FAILURE(CheckMove(workspace, request, baselineFiles));
        }
        else if (row == "invalid-sources")
        {
            ASSERT_NO_FATAL_FAILURE(CheckInvalidSources(workspace, request, baselineFiles));
        }
        else if (row == "storage")
        {
            ASSERT_NO_FATAL_FAILURE(CheckStorage(request, *baseline, baselineFiles));
        }
        else if (row == "multi-value")
        {
            ASSERT_NO_FATAL_FAILURE(CheckMultiValue(workspace, request, *baseline, baselineFiles));
        }
        else if (row == "degradation")
        {
            ASSERT_NO_FATAL_FAILURE(CheckDegradation(request, *baseline, baselineFiles));
        }
        else if (row == "conflict")
        {
            ASSERT_NO_FATAL_FAILURE(CheckConflict(workspace, request, *baseline, baselineFiles));
        }
        else
        {
            ASSERT_NO_FATAL_FAILURE(CheckTargetAndTools(workspace, *tools, *baseline, baselineFiles));
        }
    }
}
#endif
} // namespace
} // namespace pg::build::test
