#include "AssetWorkspace.h"
#include "BuiltinBuilder.h"
#include "ForgeCook.h"
#include "TestWorkspace.h"

#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace pg::build::test
{
namespace
{
namespace fs = std::filesystem;
using namespace asset_tools;
using asset_tools::test::WriteAssetFixture;

constexpr ProductId kMeshId{.Asset = {.Low = 0x4000}};
constexpr ProductId kTextureId{.Asset = {.Low = 0x5000}};
constexpr std::string_view kMeshMeta =
    R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})";
constexpr std::string_view kTextureMeta =
    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})";
// 8×4 RGBA 测试纹理，包含未压缩的 PNG 数据块。
constexpr std::string_view kPng{"\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52"
                                "\x00\x00\x00\x08\x00\x00\x00\x04\x08\x06\x00\x00\x00\xb3\xcd\x7e"
                                "\xf0\x00\x00\x00\x8f\x49\x44\x41\x54\x78\x01\x01\x84\x00\x7b\xff"
                                "\x00\x00\x00\x50\xff\x18\x00\x50\xff\x30\x00\x50\xff\x48\x00\x50"
                                "\xff\x60\x00\x50\xff\x78\x00\x50\xff\x90\x00\x50\xff\xa8\x00\x50"
                                "\xff\x00\x00\x3c\x50\xff\x18\x3c\x50\xff\x30\x3c\x50\xff\x48\x3c"
                                "\x50\xff\x60\x3c\x50\xff\x78\x3c\x50\xff\x90\x3c\x50\xff\xa8\x3c"
                                "\x50\xff\x00\x00\x78\x50\xff\x18\x78\x50\xff\x30\x78\x50\xff\x48"
                                "\x78\x50\xff\x60\x78\x50\xff\x78\x78\x50\xff\x90\x78\x50\xff\xa8"
                                "\x78\x50\xff\x00\x00\xb4\x50\xff\x18\xb4\x50\xff\x30\xb4\x50\xff"
                                "\x48\xb4\x50\xff\x60\xb4\x50\xff\x78\xb4\x50\xff\x90\xb4\x50\xff"
                                "\xa8\xb4\x50\xff\xd4\xc6\x3f\xa1\x0d\xcd\x58\xf3\x00\x00\x00\x00"
                                "\x49\x45\x4e\x44\xae\x42\x60\x82",
                                200};

std::string ReadFixture(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{stream}, {}};
}

std::string Hex(std::span<const std::byte> bytes)
{
    constexpr std::string_view kDigits{"0123456789abcdef"};
    std::string value;
    for (const auto byte : bytes)
    {
        const auto number = std::to_integer<unsigned>(byte);
        value += kDigits.at(number >> 4U);
        value += kDigits.at(number & 15U);
    }
    return value;
}

std::uint32_t U32(std::span<const std::byte> bytes, std::size_t offset)
{
    std::uint32_t result{};
    unsigned shift{};
    for (const auto byte : bytes.subspan(offset, 4))
    {
        result |= std::to_integer<std::uint32_t>(byte) << shift;
        shift += 8;
    }
    return result;
}

class ForgeCook : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto work = pg::test::CreateTestWorkspace(cwd, "Run-" + std::to_string(run));
        ASSERT_TRUE(work);
        Root = *work;
    }

    [[nodiscard]] static ddc::Result<ForgeTools> Tools(const fs::path& patch = Patch())
    {
        return LoadForgeTools(PANGU_RENDER_ASSET_TOOL, PANGU_FORGE_CONVERTER, patch);
    }

    [[nodiscard]] static fs::path Patch()
    {
        return fs::path{PANGU_FORGE_FIXTURE_ROOT} /
               "Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch";
    }

    [[nodiscard]] std::expected<CookPlan, CookError> Plan(ProductId id, std::string_view target) const
    {
        const std::array owners{AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kEngine, .Id = "engine"}}};
        const AssetDomainInputs domains{.Owners = owners};
        const std::array mounts{
            AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = Root / "Assets", .Owner = "engine"},
        };
        AssetRegistry registry;
        const auto scan = registry.Refresh({.Mounts = mounts, .Analysis = {.Target = target, .Domains = &domains}});
        const std::array roots{id};
        return PlanCook(scan, {.Mounts = mounts, .Domains = domains, .Roots = roots});
    }

    [[nodiscard]] const fs::path& RunRoot() const { return Root; }

private:
    fs::path Root;
};

TEST_F(ForgeCook, FullBytes)
{
    auto tools = Tools();
    ASSERT_TRUE(tools) << tools.error().Reason;
    const auto source = fs::path{PANGU_FORGE_FIXTURE_ROOT} / "Projects/OriginGame/Assets/Meshes";
    const auto gltf = ReadFixture(source / "wall.gltf");
    auto vertices = ReadFixture(source / "wall-data.bin");
    const auto meshes = RunRoot() / "Assets/Meshes";
    WriteAssetFixture(meshes / "wall.gltf", gltf);
    WriteAssetFixture(meshes / "wall.gltf.meta", kMeshMeta);
    WriteAssetFixture(meshes / "wall-data.bin", vertices);

    const auto plan = Plan(kMeshId, "Windows");
    ASSERT_TRUE(plan) << plan.error().Issue.Reason;
    BuildSettings settings{.Target = "Windows", .MeshFingerprint = tools->Fingerprint};
    const auto tasks = PlanTasks(*plan, settings);
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    const auto& task = tasks->front();
    const auto scratch = RunRoot() / "Scratch";
    tools->ValidationScratch = scratch;
    const auto first = RunForge(task, *tools, scratch);
    ASSERT_TRUE(first) << first.error().Reason;
    const auto second = RunForge(task, *tools, scratch);
    ASSERT_TRUE(second) << second.error().Reason;
    const auto& meshRun1 = *first;
    const auto& meshRun2 = *second;
    EXPECT_EQ(meshRun1, meshRun2);
    EXPECT_TRUE(ValidateForge(task, meshRun1, *tools));
    const auto invalid = ValidateForge(task, std::span{meshRun1}.first(meshRun1.size() - 1U), *tools);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().Code, ddc::ErrorCode::kInvalid);

    const auto original = DescribeTask(task);
    ASSERT_TRUE(original) << original.error().Reason;
    const auto changedPatch = RunRoot() / "forge.patch";
    WriteAssetFixture(changedPatch, ReadFixture(Patch()) + "\n");
    const auto otherTools = Tools(changedPatch);
    ASSERT_TRUE(otherTools) << otherTools.error().Reason;
    settings.MeshFingerprint = otherTools->Fingerprint;
    const auto changed = PlanTasks(*plan, settings);
    ASSERT_TRUE(changed) << changed.error().Reason;
    const auto patched = DescribeTask(changed->front());
    ASSERT_TRUE(patched) << patched.error().Reason;
    const auto meshKey = original->Key;
    const auto changedPatchKey = patched->Key;
    EXPECT_NE(meshKey, changedPatchKey);
    EXPECT_FALSE(RunForge(task, *otherTools, scratch));
    EXPECT_FALSE(ValidateForge(task, meshRun1, *otherTools));

    ASSERT_GT(vertices.size(), 2U);
    vertices.at(2) = static_cast<char>(static_cast<unsigned char>(vertices.at(2)) ^ 0x20U);
    WriteAssetFixture(meshes / "wall-data.bin", vertices);
    const auto editedPlan = Plan(kMeshId, "Windows");
    ASSERT_TRUE(editedPlan) << editedPlan.error().Issue.Reason;
    settings.MeshFingerprint = tools->Fingerprint;
    const auto edited = PlanTasks(*editedPlan, settings);
    ASSERT_TRUE(edited) << edited.error().Reason;
    const auto result = RunForge(edited->front(), *tools, scratch);
    ASSERT_TRUE(result) << result.error().Reason;
    const auto meshHash = ddc::HashBytes(meshRun1);
    const auto changedVerticesHash = ddc::HashBytes(*result);
    EXPECT_NE(meshHash, changedVerticesHash);

    auto moved = task;
    for (auto& input : moved.Inputs)
    {
        if (input.File.Key == moved.SourceKey)
        {
            input.RelativePath = "Relocated/wall.gltf";
        }
    }
    const auto movedMeshWithoutBuffer = RunForge(moved, *tools, scratch);
    EXPECT_FALSE(movedMeshWithoutBuffer.has_value());
    for (auto& input : moved.Inputs)
    {
        if (input.File.Role == FileRole::kAuxiliary)
        {
            input.RelativePath = "Relocated/wall-data.bin";
        }
    }
    const auto relocated = RunForge(moved, *tools, scratch);
    ASSERT_TRUE(relocated) << relocated.error().Reason;
    EXPECT_EQ(*relocated, meshRun1);
    std::stop_source cancel;
    tools->Stop = cancel.get_token();
    EXPECT_TRUE(cancel.request_stop());
    EXPECT_FALSE(RunForge(task, *tools, scratch));
    EXPECT_TRUE(fs::is_empty(scratch));
}

TEST_F(ForgeCook, InterruptedCachedValidation)
{
    using namespace std::chrono_literals;
    auto tools = LoadForgeTools(PANGU_FORGE_VALIDATION_WORKER, PANGU_FORGE_CONVERTER, Patch());
    ASSERT_TRUE(tools) << tools.error().Reason;
    const auto scratch = RunRoot() / "Scratch";
    tools->ValidationScratch = scratch;
    const auto started = scratch / "validator-started";
    const auto released = scratch / "validator-release";
    const auto domain =
        ddc::ResolveDomain({.Type = ddc::DomainType::kEngine, .BuildRoot = RunRoot() / "Build", .Checkout = RunRoot()});
    ASSERT_TRUE(domain) << domain.error().Reason;
    auto cache = ddc::OpenCache(*domain, {});
    ASSERT_TRUE(cache) << cache.error().Reason;
    const ddc::ValueSpec spec{.Name = "mesh", .Format = "geometry-tf", .Version = 1};
    BuildTask task;
    task.Kind = BuildTaskKind::kMesh;
    task.SourceKey = "/Test/mesh.gltf";
    task.Fingerprint = tools->Fingerprint;
    task.Outputs.resize(1);
    task.Outputs.front().Format = spec.Format;
    const ddc::Request request{
        .ExpectedValues = {spec},
        .Validate = [&](std::span<const ddc::Value> values)
        { return ValidateForge(task, values.front().Data, *tools); },
    };
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(scratch, error)) << error.message();
    WriteAssetFixture(released, "release");
    const auto warm =
        cache->GetOrBuild(request, [&] -> ddc::Result<std::vector<ddc::Value>>
                          { return std::vector{ddc::Value{.Spec = spec, .Data = {std::byte{1}}, .Metadata = {}}}; });
    ASSERT_TRUE(warm) << warm.error().Reason;
    ASSERT_TRUE(fs::remove(released, error)) << error.message();
    ASSERT_TRUE(fs::remove(started, error)) << error.message();

    const auto exitThree = scratch / "validator-exit-3";
    WriteAssetFixture(exitThree, "exit");
    const auto interrupted = cache->GetOrBuild(request, {});
    ASSERT_FALSE(interrupted);
    EXPECT_EQ(interrupted.error().Code, ddc::ErrorCode::kValidationUnavailable);
    EXPECT_TRUE(interrupted.error().Reason.contains("完成凭据"));
    EXPECT_EQ(cache->Counters().Generations, 1U);
    ASSERT_TRUE(fs::remove(exitThree, error)) << error.message();
    ASSERT_TRUE(fs::remove(started, error)) << error.message();
    EXPECT_TRUE(fs::is_empty(scratch, error)) << error.message();

    tools->Timeout = 3s;
    const auto timeout = cache->GetOrBuild(request, {});
    ASSERT_FALSE(timeout);
    EXPECT_EQ(timeout.error().Code, ddc::ErrorCode::kValidationUnavailable);
    EXPECT_TRUE(timeout.error().Reason.contains("超时"));
    ASSERT_TRUE(fs::remove(started, error)) << error.message();
    EXPECT_TRUE(fs::is_empty(scratch, error)) << error.message();

    std::stop_source stop;
    tools->Stop = stop.get_token();
    tools->Timeout = 10s;
    std::jthread cancel(
        [&](const std::stop_token& done)
        {
            while (!done.stop_requested())
            {
                std::error_code probe;
                if (fs::exists(started, probe))
                {
                    stop.request_stop();
                    return;
                }
                std::this_thread::sleep_for(20ms);
            }
        });
    const auto cancelled = cache->GetOrBuild(request, {});
    cancel.request_stop();
    cancel.join();
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().Code, ddc::ErrorCode::kValidationUnavailable);
    EXPECT_TRUE(cancelled.error().Reason.contains("取消"));
    ASSERT_TRUE(fs::remove(started, error)) << error.message();
    EXPECT_TRUE(fs::is_empty(scratch, error)) << error.message();

    tools->Stop = {};
    WriteAssetFixture(released, "release");
    const auto hit = cache->GetOrBuild(request, {});
    ASSERT_TRUE(hit) << hit.error().Reason;
    EXPECT_EQ(hit->Status(), ddc::Outcome::kHit);
    EXPECT_EQ(cache->Counters().Generations, 1U);
}

TEST_F(ForgeCook, TargetAndSize)
{
    auto tools = Tools();
    ASSERT_TRUE(tools) << tools.error().Reason;
    ForgeStatistics stats;
    tools->Statistics = &stats;
    const auto textures = RunRoot() / "Assets";
    WriteAssetFixture(textures / "base.png", kPng);
    WriteAssetFixture(textures / "base.png.meta", kTextureMeta);
    const auto scratch = RunRoot() / "Scratch";
    const auto plan = Plan(kTextureId, "Windows");
    ASSERT_TRUE(plan) << plan.error().Issue.Reason;
    BuildSettings settings{
        .Target = "Windows",
        .TextureFingerprint = tools->Fingerprint,
        .DefaultTextureMaxSize = 4,
        .PublicTextureMaxSize = 4,
    };
    const auto desktop = PlanTasks(*plan, settings);
    ASSERT_TRUE(desktop) << desktop.error().Reason;
    const auto& task = desktop->front();
    const auto full = RunForge(task, *tools, scratch);
    ASSERT_TRUE(full) << full.error().Reason;
    const auto desktopMagic = Hex(std::span{*full}.first(4));
    EXPECT_EQ(desktopMagic, "44445320");
    const auto longestEdgeAfterLimit = U32(*full, 16);
    EXPECT_EQ(longestEdgeAfterLimit, 4);
    EXPECT_EQ(U32(*full, 12), 2);
    EXPECT_FALSE(ValidateForge(task, std::span{*full}.first(full->size() - 1U), *tools));
    auto cubemapHeader = *full;
    // DDS caps2 位于偏移 112，立方体标志为 0x200。
    cubemapHeader.at(113) |= std::byte{0x02};
    EXPECT_FALSE(ValidateForge(task, cubemapHeader, *tools));
    auto volumeHeader = *full;
    // DDS flags 的深度标志为 0x800000，单独翻转该标志不能改变资源维度。
    volumeHeader.at(10) |= std::byte{0x80};
    EXPECT_FALSE(ValidateForge(task, volumeHeader, *tools));
    auto extraPitch = *full;
    extraPitch.at(20) = std::byte{0x10};
    EXPECT_FALSE(ValidateForge(task, extraPitch, *tools));
    auto conflictingColorLayout = *full;
    conflictingColorLayout.at(88) = std::byte{0x08};
    EXPECT_FALSE(ValidateForge(task, conflictingColorLayout, *tools));

    settings.DefaultTextureMaxSize = 8;
    const auto unscaled = PlanTasks(*plan, settings);
    ASSERT_TRUE(unscaled) << unscaled.error().Reason;
    const auto fullSize = RunForge(unscaled->front(), *tools, scratch);
    ASSERT_TRUE(fullSize) << fullSize.error().Reason;
    EXPECT_EQ(U32(*fullSize, 16), 8);
    EXPECT_EQ(U32(*fullSize, 12), 4);

    for (const auto* target : {"Android", "iOS"})
    {
        settings.Target = target;
        settings.DefaultTextureMaxSize = 4;
        const auto mobilePlan = Plan(kTextureId, target);
        ASSERT_TRUE(mobilePlan) << mobilePlan.error().Issue.Reason;
        const auto mobile = PlanTasks(*mobilePlan, settings);
        ASSERT_TRUE(mobile) << mobile.error().Reason;
        const auto converted = RunForge(mobile->front(), *tools, scratch);
        ASSERT_TRUE(converted) << converted.error().Reason;
        const auto mobileMagic = Hex(std::span{*converted}.first(12));
        EXPECT_EQ(mobileMagic, "ab4b5458203131bb0d0a1a0a");
        EXPECT_EQ(U32(*converted, 36), 4);
        EXPECT_EQ(U32(*converted, 40), 2);
    }

    for (const auto* target : {"Linux", "macOS"})
    {
        settings.Target = target;
        const auto desktopPlan = Plan(kTextureId, target);
        ASSERT_TRUE(desktopPlan) << desktopPlan.error().Issue.Reason;
        const auto variants = PlanTasks(*desktopPlan, settings);
        ASSERT_TRUE(variants) << variants.error().Reason;
        const auto converted = RunForge(variants->front(), *tools, scratch);
        ASSERT_TRUE(converted) << converted.error().Reason;
        EXPECT_EQ(Hex(std::span{*converted}.first(4)), desktopMagic);
    }

    settings.Target = "Windows";
    settings.DefaultTextureMaxSize = 2;
    const auto thin = PlanTasks(*plan, settings);
    ASSERT_TRUE(thin) << thin.error().Reason;
    const auto singleRow = RunForge(thin->front(), *tools, scratch);
    ASSERT_TRUE(singleRow) << singleRow.error().Reason;
    EXPECT_EQ(U32(*singleRow, 16), 2);
    EXPECT_EQ(U32(*singleRow, 12), 1);

    settings.DefaultTextureMaxSize = 1;
    const auto tiny = PlanTasks(*plan, settings);
    ASSERT_TRUE(tiny) << tiny.error().Reason;
    const auto onePixel = RunForge(tiny->front(), *tools, scratch);
    ASSERT_TRUE(onePixel) << onePixel.error().Reason;
    EXPECT_EQ(U32(*onePixel, 16), 1);
    EXPECT_EQ(U32(*onePixel, 12), 1);

    auto corrupt = task;
    corrupt.Inputs.front().Bytes.resize(24);
    EXPECT_FALSE(RunForge(corrupt, *tools, scratch));
    EXPECT_TRUE(fs::is_empty(scratch));

    auto request = DescribeTask(task);
    ASSERT_TRUE(request) << request.error().Reason;
    const auto validate = request->Validate;
    request->Validate = [&](std::span<const ddc::Value> values) -> ddc::Result<void>
    {
        if (auto checked = validate(values); !checked)
        {
            return checked;
        }
        return ValidateForge(task, values.front().Data, *tools);
    };
    const auto domain =
        ddc::ResolveDomain({.Type = ddc::DomainType::kEngine, .BuildRoot = RunRoot() / "Build", .Checkout = RunRoot()});
    ASSERT_TRUE(domain) << domain.error().Reason;
    auto cache = ddc::OpenCache(*domain, {});
    ASSERT_TRUE(cache) << cache.error().Reason;
    const auto generate = [&] -> ddc::Result<std::vector<ddc::Value>>
    {
        auto converted = RunForge(task, *tools, scratch);
        if (!converted)
        {
            return std::unexpected(converted.error());
        }
        return std::vector{
            ddc::Value{
                .Spec = request->ExpectedValues.front(),
                .Data = std::move(*converted),
            },
        };
    };
    const auto cold = cache->GetOrBuild(*request, generate);
    ASSERT_TRUE(cold) << cold.error().Reason;
    ASSERT_EQ(cold->Status(), ddc::Outcome::kBuilt);
    const auto conversions = stats.ConverterStarts;
    const auto validations = stats.Validations;
    const auto warm = cache->GetOrBuild(*request, generate);
    ASSERT_TRUE(warm) << warm.error().Reason;
    EXPECT_EQ(warm->Status(), ddc::Outcome::kHit);
    const auto converterStartsOnHit = stats.ConverterStarts - conversions;
    EXPECT_EQ(converterStartsOnHit, 0);
    EXPECT_GT(stats.Validations, validations);
}
} // namespace
} // namespace pg::build::test
