#include "AssetDatabaseProcess.h"
#include "AssetWorkspace.h"
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <fileapi.h>
#include <handleapi.h>
#include <winnt.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace pg::asset_tools::test
{
namespace
{
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;
constexpr std::string_view kTextureMeta =
    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})";
constexpr std::string_view kMaterial =
    R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":"00000000000000000000000000005000"})";
constexpr std::string_view kMeshMeta =
    R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})";
constexpr std::string_view kGltf = R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Wall-Data.bin","byteLength":4}]})";
constexpr std::string_view kScene = R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000",
    "nodes":[{"id":"00000000000000000000000000001001","name":"CacheFixture","parent":null,"components":[
    {"id":"70672e7363656e650000000000000002","fields":[
    {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000004000\"}","reference":null}},
    {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006000\"}","reference":null}}]}]}],"placements":[],"overrides":[]})";
constexpr std::string_view kExternalMaterial =
    R"({"version":1,"asset":"00000000000000000000000000006001",
    "baseColorTexture":{"asset":"00000000000000000000000000007000","location":"External","load":"Soft"}})";
constexpr std::string_view kMapping = R"({"version":2,"asset":"00000000000000000000000000003000",
    "block":true,"bindings":[{"action":"Gameplay.Jump","type":"Digital","behavior":"State",
    "device":"Keyboard","control":"Keyboard.W","consume":false}]})";

bool HasIssue(const Json& result, AssetIssueCategory category, std::string_view key, std::string_view location)
{
    return std::ranges::any_of(
        result.at("snapshot").at("issues"), [&](const Json& issue)
        { return issue.at(0) == category && issue.at(1) == Json(key) && issue.at(2) == Json(location); });
}

Bytes ReadBytes(const fs::path& file)
{
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void WriteBytes(const fs::path& file, const Bytes& bytes)
{
    // 缓存测试按字节构造独立磁盘输入。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    WriteAssetFixture(file, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

Bytes ReplacePayload(Json envelope, const Bytes& payload)
{
    constexpr std::uint64_t kOffset = 14695981039346656037ULL;
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    auto digest = kOffset;
    for (const auto byte : payload)
    {
        digest = (digest ^ byte) * kPrime;
    }
    envelope.at(2) = digest;
    envelope.at(3) = Json::binary(payload);
    return Json::to_cbor(envelope);
}

bool WaitForFile(const fs::path& file)
{
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 12s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::error_code error;
        if (fs::exists(file, error))
        {
            return true;
        }
        std::this_thread::sleep_for(5ms);
    }
    return false;
}

class AssetDatabase : public AssetWorkspace
{
protected:
    void SetUp() override
    {
        AssetWorkspace::SetUp();
        if (HasFatalFailure())
        {
            return;
        }
        Project = WorkspaceRoot() / "Assets";
        Cache = WorkspaceRoot() / "Build" / "AssetDatabase";
        WriteAssetFixture(Project / "Surface.png", "AAAA");
        WriteAssetFixture(Project / "Surface.png.meta", kTextureMeta);
        WriteAssetFixture(Project / "Brick.material", kMaterial);
        WriteAssetFixture(Project / "Models" / "Wall.gltf", kGltf);
        WriteAssetFixture(Project / "Models" / "Wall.gltf.meta", kMeshMeta);
        WriteAssetFixture(Project / "Models" / "Wall-Data.bin", "data");
        WriteAssetFixture(Project / "Readme.bin", "loose input");
    }

    void Scan(std::string_view mode, Json& result, std::string_view configuration = "default")
    {
        const auto output = WorkspaceRoot() / "refresh.json";
        ASSERT_EQ(RunWorker(Project, Cache, output, mode, configuration), 0);
        ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(output, result));
    }

    void Compare(std::string_view mode, Json& actual, const Json& expectedHits,
                 std::string_view configuration = "default")
    {
        Json baseline;
        ASSERT_NO_FATAL_FAILURE(Scan("disabled", baseline, configuration));
        ASSERT_NO_FATAL_FAILURE(Scan(mode, actual, configuration));
        EXPECT_EQ(actual.at("snapshot"), baseline.at("snapshot"));
        EXPECT_EQ(actual.at("hits"), expectedHits);
    }

    [[nodiscard]] const fs::path& ProjectRoot() const { return Project; }
    [[nodiscard]] const fs::path& CacheRoot() const { return Cache; }
    void UseProject(fs::path project) { Project = std::move(project); }

private:
    fs::path Project;
    fs::path Cache;
};

TEST_F(AssetDatabase, ColdWarmParity)
{
    constexpr std::string_view kFixtureConfiguration = "mapping";
    auto world = Json::parse(kScene);
    auto prefab = world;
    prefab.at("kind") = "prefab";
    prefab.at("asset") = "00000000000000000000000000002000";
    world.at("placements")
        .push_back({
            {"id", "00000000000000000000000000001020"},
            {"asset", prefab.at("asset")},
            {"kind", "prefab"},
            {"parent", nullptr},
        });
    world.at("overrides").push_back(Json::parse(R"({"top":"00000000000000000000000000001020",
        "object":{"placements":[],"node":"00000000000000000000000000001001"},
        "component":"70672e7363656e650000000000000002","field":"00000000000000000000000000000002",
        "original":{"type":"70672e7363656e650000000000000002",
        "json":"{\"asset\":\"00000000000000000000000000006000\",\"load\":\"Soft\"}","reference":null}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "Panel.prefab", prefab.dump()));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "World.scene", world.dump()));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "Controls.input", kMapping));
    AssetTree before;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(ProjectRoot(), before));
    Json baseline;
    ASSERT_NO_FATAL_FAILURE(Scan("disabled", baseline, kFixtureConfiguration));
    Json readOnly;
    ASSERT_NO_FATAL_FAILURE(Scan("read", readOnly, kFixtureConfiguration));
    EXPECT_FALSE(fs::exists(CacheRoot()));
    EXPECT_EQ(readOnly.at("read"), AssetCacheRead::kMissing);
    EXPECT_EQ(baseline.at("snapshot"), readOnly.at("snapshot"));
    EXPECT_TRUE(baseline.at("snapshot").at("issues").empty());

    Json cold;
    ASSERT_NO_FATAL_FAILURE(Scan("write", cold, kFixtureConfiguration));
    EXPECT_EQ(cold.at("write"), AssetCacheWrite::kWritten);
    EXPECT_EQ(cold.at("snapshot"), baseline.at("snapshot"));
    EXPECT_TRUE(cold.at("hits").empty());
    const auto index = CacheRoot() / "index.cbor";
    ASSERT_TRUE(fs::is_regular_file(index));
    const auto encoded = ReadBytes(index);
    EXPECT_FALSE(std::string(encoded.begin(), encoded.end()).contains("CacheFixture"));
    const auto lastWrite = fs::last_write_time(index);

    Json warm;
    ASSERT_NO_FATAL_FAILURE(Scan("read", warm, kFixtureConfiguration));
    EXPECT_EQ(warm.at("snapshot"), baseline.at("snapshot"));
    const auto all = Json::array({
        "/Game/brick.material",
        "/Game/controls.input",
        "/Game/models/wall.gltf",
        "/Game/panel.prefab",
        "/Game/surface.png",
        "/Game/world.scene",
    });
    EXPECT_EQ(warm.at("hits"), all);
    EXPECT_EQ(warm.at("hits").size(), warm.at("snapshot").at("sources").size());
    EXPECT_FALSE(warm.at("hits").empty());
    EXPECT_EQ(warm.at("read"), AssetCacheRead::kReady);
    ASSERT_NO_FATAL_FAILURE(Compare("read", warm, all, "mapping-priority"));
    EXPECT_NE(warm.at("snapshot"), baseline.at("snapshot"));

    ASSERT_NO_FATAL_FAILURE(Scan("write", warm, kFixtureConfiguration));
    EXPECT_EQ(warm.at("write"), AssetCacheWrite::kUnchanged);
    EXPECT_EQ(fs::last_write_time(index), lastWrite);
    ASSERT_TRUE(fs::remove(index));
    Json rebuilt;
    ASSERT_NO_FATAL_FAILURE(Scan("write", rebuilt, kFixtureConfiguration));
    EXPECT_EQ(rebuilt.at("snapshot"), baseline.at("snapshot"));
    EXPECT_EQ(rebuilt.at("write"), AssetCacheWrite::kWritten);
    EXPECT_TRUE(rebuilt.at("hits").empty());
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(ProjectRoot(), after));
    EXPECT_EQ(before, after);
}

TEST_F(AssetDatabase, Invalidation)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "World.scene", kScene));
    Json result;
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, Json::array()));
    const auto sameScene = Json::array({"/Game/brick.material", "/Game/models/wall.gltf", "/Game/world.scene"});
    const auto png = ProjectRoot() / "Surface.png";
    const auto meta = ProjectRoot() / "Surface.png.meta";
    std::error_code error;
    const auto oldTime = fs::last_write_time(png, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(png, "BBBB"));
    fs::last_write_time(png, oldTime, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, sameScene));

    auto texture = Json::parse(kTextureMeta);
    texture.at("settings") = Json{{"maxSize", 64}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(meta, texture.dump()));
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, sameScene));

    const auto moved = ProjectRoot() / "Moved";
    fs::create_directory(moved, error);
    ASSERT_FALSE(error);
    for (const auto* name : {"Wall.gltf", "Wall.gltf.meta"})
    {
        fs::rename(ProjectRoot() / "Models" / name, moved / name, error);
        ASSERT_FALSE(error);
    }
    const auto nonMesh = Json::array({"/Game/brick.material", "/Game/surface.png", "/Game/world.scene"});
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, nonMesh));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kUnreadable, "/Game/moved/wall.gltf", "/buffers/0/uri"));
    EXPECT_FALSE(result.at("snapshot").dump().contains("/Game/models/wall.gltf"));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(moved / "Wall-Data.bin", "new!"));
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, nonMesh));
    EXPECT_TRUE(result.at("snapshot").dump().contains("/Game/moved/wall-data.bin"));
    const auto all =
        Json::array({"/Game/brick.material", "/Game/moved/wall.gltf", "/Game/surface.png", "/Game/world.scene"});
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, all));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(moved / "Wall-Data.bin", "edit"));
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, nonMesh));

    ASSERT_NO_FATAL_FAILURE(Compare("write", result, all));
    EXPECT_TRUE(result.at("snapshot").at("issues").empty());
    ASSERT_NO_FATAL_FAILURE(Compare(
        "read", result, Json::array({"/Game/brick.material", "/Game/moved/wall.gltf", "/Game/surface.png"}), "schema"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kInvalidField, "/Game/world.scene", "/nodes/0/components/0/id"));
    EXPECT_FALSE(result.at("hits").dump().contains("/Game/world.scene"));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "External.material", kExternalMaterial));
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, all));
    EXPECT_TRUE(result.at("snapshot").at("issues").empty());
    const auto withExternal = Json::array({
        "/Game/brick.material",
        "/Game/external.material",
        "/Game/moved/wall.gltf",
        "/Game/surface.png",
        "/Game/world.scene",
    });
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, withExternal, "external-kind"));
    EXPECT_TRUE(
        HasIssue(result, AssetIssueCategory::kReferenceKindMismatch, "/Game/external.material", "/baseColorTexture"));
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, Json::array(), "parser"));
    EXPECT_EQ(result.at("read"), AssetCacheRead::kContextMismatch);

    ASSERT_TRUE(fs::remove(png, error));
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::remove(meta, error));
    ASSERT_FALSE(error);
    const auto wrong = ProjectRoot() / "Wrong.gltf";
    const auto wrongMeta = ProjectRoot() / "Wrong.gltf.meta";
    auto mesh = Json::parse(kMeshMeta);
    mesh.at("asset") = texture.at("asset");
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(wrong, R"({"asset":{"version":"2.0"}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(wrongMeta, mesh.dump()));
    const auto withoutTexture =
        Json::array({"/Game/brick.material", "/Game/external.material", "/Game/moved/wall.gltf", "/Game/world.scene"});
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, withoutTexture));
    EXPECT_TRUE(
        HasIssue(result, AssetIssueCategory::kReferenceKindMismatch, "/Game/brick.material", "/baseColorTexture"));
    ASSERT_TRUE(fs::remove(wrong, error));
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::remove(wrongMeta, error));
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, withoutTexture));
    EXPECT_TRUE(
        HasIssue(result, AssetIssueCategory::kUnresolvedReference, "/Game/brick.material", "/baseColorTexture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(png, "BBBB"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(meta, texture.dump()));
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, withoutTexture));
    EXPECT_TRUE(result.at("snapshot").at("issues").empty());
}

TEST_F(AssetDatabase, Recovery)
{
    Json result;
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, Json::array()));
    const auto index = CacheRoot() / "index.cbor";
    const auto pristine = ReadBytes(index);
    ASSERT_GT(pristine.size(), 8U);
    const auto envelope = Json::from_cbor(pristine, true, false);
    ASSERT_TRUE(envelope.is_array());
    auto payload = Json::from_cbor(envelope.at(3).get_binary(), true, false);
    ASSERT_TRUE(payload.is_array());
    ASSERT_EQ(payload.size(), 3U);

    const auto check = [&](const Bytes& bytes, AssetCacheRead reason)
    {
        ASSERT_NO_FATAL_FAILURE(WriteBytes(index, bytes));
        ASSERT_NO_FATAL_FAILURE(Compare("read", result, Json::array()));
        EXPECT_EQ(result.at("read"), reason);
        EXPECT_EQ(ReadBytes(index), bytes);
    };
    auto truncated = pristine;
    truncated.pop_back();
    ASSERT_NO_FATAL_FAILURE(check(truncated, AssetCacheRead::kMalformed));
    // 声明 2^64-1 个数组元素。长度检查必须在 DOM 分配前拒绝。
    const Bytes oversizedArray{0x9b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    ASSERT_NO_FATAL_FAILURE(check(ReplacePayload(envelope, oversizedArray), AssetCacheRead::kMalformed));
    auto corrupt = envelope;
    corrupt.at(2) = 0;
    ASSERT_NO_FATAL_FAILURE(check(Json::to_cbor(corrupt), AssetCacheRead::kDigestMismatch));
    auto duplicates = payload;
    duplicates.push_back(payload.front());
    ASSERT_NO_FATAL_FAILURE(check(ReplacePayload(envelope, Json::to_cbor(duplicates)), AssetCacheRead::kInvalidRecord));
    auto incomplete = payload;
    incomplete.at(0).at(10) = Json::array();
    ASSERT_NO_FATAL_FAILURE(check(ReplacePayload(envelope, Json::to_cbor(incomplete)), AssetCacheRead::kInvalidRecord));
    payload.at(0).at(0).at(1) = "../outside.material";
    ASSERT_NO_FATAL_FAILURE(check(ReplacePayload(envelope, Json::to_cbor(payload)), AssetCacheRead::kInvalidRecord));

    std::error_code error;
    constexpr auto kOversizedFile = std::uintmax_t{17} * 1024U * 1024U;
    fs::resize_file(index, kOversizedFile, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, Json::array()));
    EXPECT_EQ(result.at("read"), AssetCacheRead::kTooLarge);
    ASSERT_NO_FATAL_FAILURE(WriteBytes(index, pristine));
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, Json::array(), "target"));
    EXPECT_EQ(result.at("read"), AssetCacheRead::kContextMismatch);
    const auto original = ProjectRoot();
    UseProject(WorkspaceRoot() / "OtherAssets");
    fs::copy(original, ProjectRoot(), fs::copy_options::recursive, error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, Json::array()));
    EXPECT_EQ(result.at("read"), AssetCacheRead::kContextMismatch);
    UseProject(original);

    const auto all = Json::array({"/Game/brick.material", "/Game/models/wall.gltf", "/Game/surface.png"});
    const auto stage = CacheRoot() / "index.cbor.tmp";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(stage / "unrelated", "keep"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "Orphan.png.meta", kTextureMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(ProjectRoot() / "Surface.png", "BBBB"));
    const auto unaffected = Json::array({"/Game/brick.material", "/Game/models/wall.gltf"});
#ifdef _WIN32
    {
        // 保持读句柄且拒绝删除共享，令替换在临时文件校验成功后失败。
        auto* const handle = CreateFileW(index.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        ASSERT_NE(handle, INVALID_HANDLE_VALUE);
        const std::unique_ptr<void, decltype(&CloseHandle)> reader(handle, CloseHandle);
        ASSERT_NO_FATAL_FAILURE(Compare("write", result, unaffected));
        EXPECT_EQ(result.at("write"), AssetCacheWrite::kFailed);
        EXPECT_EQ(ReadBytes(index), pristine);
        ASSERT_NO_FATAL_FAILURE(Compare("read", result, unaffected));
    }
#endif
    const auto pausedOutput = WorkspaceRoot() / "paused-writer.json";
    auto signal = pausedOutput;
    signal += ".staged";
    auto resume = pausedOutput;
    resume += ".resume";
    int writerStatus{};
    std::jthread writer(
        [&] { writerStatus = RunWorker(ProjectRoot(), CacheRoot(), pausedOutput, "pause-write", "default"); });
    ASSERT_TRUE(WaitForFile(signal));
    EXPECT_EQ(ReadBytes(index), pristine);
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, unaffected));
    EXPECT_EQ(result.at("write"), AssetCacheWrite::kBusy);
    EXPECT_FALSE(result.at("writeReason").get<std::string>().empty());
    ASSERT_NO_FATAL_FAILURE(Compare("read", result, unaffected));
    EXPECT_TRUE(result.at("snapshot").at("files").dump().contains("/Game/orphan.png.meta"));
    EXPECT_EQ(ReadBytes(index), pristine);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(resume, "continue"));
    writer.join();
    ASSERT_EQ(writerStatus, 0);
    ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(pausedOutput, result));
    EXPECT_EQ(result.at("write"), AssetCacheWrite::kWritten);
    EXPECT_NE(ReadBytes(index), pristine);
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, all));
    EXPECT_EQ(result.at("write"), AssetCacheWrite::kUnchanged);
    EXPECT_EQ(ReadBytes(stage / "unrelated"), Bytes({'k', 'e', 'e', 'p'}));
    ASSERT_TRUE(fs::remove(stage / "unrelated", error));
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::remove(stage, error));
    ASSERT_FALSE(error);
    fs::create_directory(stage, error);
    ASSERT_FALSE(error);
    UseProject(stage);
    ASSERT_NO_FATAL_FAILURE(Compare("write", result, Json::array()));
    EXPECT_EQ(result.at("write"), AssetCacheWrite::kFailed);
    EXPECT_TRUE(fs::is_directory(stage));
    EXPECT_TRUE(fs::is_regular_file(index));
}
} // namespace
} // namespace pg::asset_tools::test
