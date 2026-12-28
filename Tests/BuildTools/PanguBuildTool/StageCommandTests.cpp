#include "StageFixture.h"

#include "BuiltinCookFixture.h"
#include "PathEncoding.h"
#include "StageBatch.h"
#include "StageCommand.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace pg::build::test
{
namespace
{
using StageCommand = StageFixture;

constexpr std::string_view kProjectId = "a7820e5409314f2b92de6f077a2e18c3";
constexpr std::string_view kFirstBatch = "abcdef12345678900000000000000001";
constexpr std::string_view kNextBatch = "abcdef12345678900000000000000002";
constexpr std::string_view kRetryBatch = "abcdef12345678900000000000000003";

[[nodiscard]] fs::path CommandWorkspace(const fs::path& root)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return root / std::to_string(stamp);
}

[[nodiscard]] Json WriteRequest(const CookWorkspace& workspace)
{
    WriteAssetFixture(workspace.Work() / "Game/Project.toml",
                      "[project]\nname = 'StageFixture'\nid = '" + std::string(kProjectId) + "'\n");
    const Json window{
        {"title", "Stage Command"}, {"width", 640}, {"height", 480}, {"mode", "Windowed"}, {"resizable", true},
    };
    return {
        {"version", 1},
        {"projectId", kProjectId},
        {"target", "Windows"},
        {"targetId", {{"platform", "Windows"}, {"architecture", "x86_64"}, {"configuration", "Debug"}}},
        {"layout", "bundle"},
        {"strategy", "shipping"},
        {"workRoot", "Build/Stage"},
        {"engineRoot", "Engine"},
        {"projectRoot", "Game"},
        {"buildRoot", "Build"},
        {"destination", "Install"},
        {"mounts", Json::array({{{"virtualPrefix", "/Game"}, {"physicalRoot", "Game/Assets"}, {"owner", "game"}}})},
        {"owners", Json::array({{{"domain", "Project"}, {"id", "game"}}})},
        {"initialMappings", Json::array()},
        {"cook", {{"roots", Json::array()}}},
        {"cache", {{"mode", "disabled"}}},
        {"tools", Json::object()},
        {"exportedTags", Json::array()},
        {"raw", Json::array()},
        {"supportFiles", Json::array()},
        {"window", window},
    };
}

struct CommandResult
{
    int Exit{};
    std::string Stdout;
    std::string Stderr;
};

[[nodiscard]] CommandResult Stage(const fs::path& request, std::string_view batch)
{
    const auto path = plugin::PathToUtf8(request, true);
    const std::array<std::string_view, 4> args{"--request", path, "--batch", batch};
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    const auto result = RunAssetStage(args);
    return {
        .Exit = result,
        .Stdout = testing::internal::GetCapturedStdout(),
        .Stderr = testing::internal::GetCapturedStderr(),
    };
}

int Verify(const fs::path& request, const fs::path& receipt, std::string_view batch)
{
    const auto requestPath = plugin::PathToUtf8(request, true);
    const auto receiptPath = plugin::PathToUtf8(receipt, true);
    const std::array<std::string_view, 6> args{"--request", requestPath, "--batch", batch, "--receipt", receiptPath};
    return RunVerifyStage(args);
}

TEST_F(StageCommand, ProducerOwnsBatch)
{
    const CookWorkspace workspace(CommandWorkspace(TestRoot()));
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto json = WriteRequest(workspace);
    const auto request = workspace.Work() / fs::path(u8"请求 空格.json");
    const auto receipt = workspace.Work() / "receipt.json";
    WriteAssetFixture(request, json.dump());
    const auto first = Stage(request, kFirstBatch);
    ASSERT_EQ(first.Exit, 0) << first.Stderr;
    EXPECT_TRUE(first.Stderr.empty());
    const auto firstReceipt = Json::parse(first.Stdout, nullptr, false);
    ASSERT_TRUE(firstReceipt.is_object());
    WriteAssetFixture(receipt, first.Stdout);
    EXPECT_EQ(Verify(request, receipt, kFirstBatch), 0);

    const auto duplicate = Stage(request, kFirstBatch);
    EXPECT_NE(duplicate.Exit, 0);
    EXPECT_TRUE(duplicate.Stdout.empty());
    json.at("raw") = Json::array({{{"key", "/Game/missing.txt"}, {"ruleLocation", "/raw/0"}}});
    WriteAssetFixture(request, json.dump());
    const auto failed = Stage(request, kNextBatch);
    EXPECT_NE(failed.Exit, 0);
    EXPECT_TRUE(failed.Stdout.empty());
    EXPECT_EQ(Verify(request, receipt, kFirstBatch), 0);
    EXPECT_NE(Verify(request, receipt, kNextBatch), 0);

    workspace.Write("missing.txt", "allowed");
    const auto next = Stage(request, kRetryBatch);
    ASSERT_EQ(next.Exit, 0) << next.Stderr;
    const auto nextReceipt = Json::parse(next.Stdout, nullptr, false);
    ASSERT_TRUE(nextReceipt.is_object());
    EXPECT_NE(firstReceipt.at("batch"), nextReceipt.at("batch"));
    EXPECT_EQ(nextReceipt.at("targetId"), "windows-x64-debug");
    WriteAssetFixture(receipt, next.Stdout);
    EXPECT_EQ(Verify(request, receipt, kRetryBatch), 0);
}

TEST_F(StageCommand, Identity)
{
    const CookWorkspace workspace(CommandWorkspace(TestRoot()));
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto original = WriteRequest(workspace);
    const auto request = workspace.Work() / "request.json";
    const auto receipt = workspace.Work() / "receipt.json";
    WriteAssetFixture(request, original.dump());
    const auto staged = Stage(request, kFirstBatch);
    ASSERT_EQ(staged.Exit, 0) << staged.Stderr;
    WriteAssetFixture(receipt, staged.Stdout);

    auto changed = original;
    changed.at("projectId") = "00000000000000000000000000000000";
    WriteAssetFixture(request, changed.dump());
    EXPECT_NE(Stage(request, kNextBatch).Exit, 0);
    changed.at("projectId") = "a7820e5409314f2b92de6f077a2e18c4";
    WriteAssetFixture(request, changed.dump());
    const auto wrongProject = Stage(request, kNextBatch);
    EXPECT_NE(wrongProject.Exit, 0);
    EXPECT_TRUE(wrongProject.Stderr.contains("[project].id"));
    changed = original;
    changed.at("targetId").at("platform") = "Linux";
    WriteAssetFixture(request, changed.dump());
    EXPECT_NE(Stage(request, kNextBatch).Exit, 0);
    changed = original;
    changed.at("targetId").at("configuration") = "Release";
    WriteAssetFixture(request, changed.dump());
    EXPECT_NE(Verify(request, receipt, kFirstBatch), 0);
    changed = original;
    changed.at("workRoot") = "Build/Other";
    WriteAssetFixture(request, changed.dump());
    EXPECT_NE(Verify(request, receipt, kFirstBatch), 0);

    changed = original;
    changed.at("projectRoot") = "Other";
    changed.at("projectId") = "a7820e5409314f2b92de6f077a2e18c4";
    WriteAssetFixture(workspace.Work() / "Other/Project.toml",
                      "[project]\nname = 'StageFixture'\nid = 'a7820e5409314f2b92de6f077a2e18c4'\n");
    WriteAssetFixture(request, changed.dump());
    EXPECT_NE(Verify(request, receipt, kFirstBatch), 0);
}

TEST_F(StageCommand, ReadsExternalDeclaration)
{
    const CookWorkspace workspace(CommandWorkspace(TestRoot()));
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto json = WriteRequest(workspace);
    const Json dependency{{"domain", "ProjectPlugin"}, {"id", "remote"}, {"requirement", "Optional"}};
    json.at("owners").front().emplace("dependencies", Json::array({dependency}));
    json.at("owners").push_back({{"domain", "ProjectPlugin"}, {"id", "remote"}, {"enabled", false}});
    json.at("cook").at("roots").push_back("00000000000000000000000000006666");
    json.emplace("externalProducts", Json::array({"/Game/provider.json"}));
    const auto path = workspace.Work() / "request.json";
    WriteAssetFixture(path, json.dump());
    auto descriptor = Json{
        {"version", 1},
        {"asset", "00000000000000000000000000005555"},
        {"kind", "Texture"},
        {"owner", {{"domain", "ProjectPlugin"}, {"id", "remote"}}},
        {"providerPluginId", "remote"},
    };
    workspace.Write("Wall.material",
                    R"({"version":1,"asset":"00000000000000000000000000006666","baseColorTexture":)"
                    R"({"asset":"00000000000000000000000000005555","load":"Soft","location":"External"}})");
    workspace.Write("provider.json", descriptor.dump());
    const auto receipt = RunStageRequest(path, kFirstBatch);
    ASSERT_TRUE(receipt) << Explain(receipt.error());
    const auto opened = OpenBatch(*receipt, receipt->Identity, kFirstBatch);
    ASSERT_TRUE(opened) << Explain(opened.error());
    const auto& external = opened->Entry.Install.ExternalProducts;
    ASSERT_EQ(external.size(), 1U);
    EXPECT_EQ(external.begin()->second.Provider, "remote");
    EXPECT_EQ(external.begin()->second.Kind, "Texture");
    EXPECT_TRUE(
        ReadCookFile(receipt->ManifestPath.parent_path() / "inputs.json").contains("Policy/Game/provider.json"));
    EXPECT_FALSE(opened->Payload.Read("Assets/provider.json", descriptor.dump().size()));

    descriptor.at("kind") = "Mesh";
    workspace.Write("provider.json", descriptor.dump());
    EXPECT_FALSE(RunStageRequest(path, kNextBatch));
    EXPECT_TRUE(OpenBatch(*receipt, receipt->Identity, kFirstBatch));
}

TEST_F(StageCommand, RejectsManagedSupportSources)
{
    const CookWorkspace workspace(CommandWorkspace(TestRoot()));
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = WriteRequest(workspace);
    constexpr std::string_view kConfigText = "internal notes";
    workspace.Write("notes.txt", kConfigText);
    workspace.Write("provider.json", R"({"version":1,"asset":"00000000000000000000000000005555","kind":"Texture",
        "owner":{"domain":"ProjectPlugin","id":"remote"},"providerPluginId":"remote"})");
    request.at("owners").push_back({{"domain", "ProjectPlugin"}, {"id", "remote"}, {"enabled", false}});
    request.emplace("externalProducts", Json::array({"/Game/provider.json"}));
    const auto path = workspace.Work() / "request.json";
    constexpr std::array<std::string_view, 5> kSources{
        "request.json",          "Game/Project.toml", "Game/Assets/provider.json", "Game/Assets/Scenes/origin.scene",
        "Game/Assets/notes.txt",
    };
    unsigned round{};
    for (const auto source : kSources)
    {
        SCOPED_TRACE(source);
        const auto batch = "abcdef1234567890000000000000000" + std::to_string(++round);
        request.at("supportFiles") = Json::array({{{"source", source}, {"path", "legal.conf"}, {"role", "config"}}});
        WriteAssetFixture(path, request.dump());
        const auto staged = Stage(path, batch);
        EXPECT_NE(staged.Exit, 0);
        EXPECT_TRUE(staged.Stdout.empty());
        EXPECT_TRUE(staged.Stderr.contains("受管输入")) << staged.Stderr;
    }

    WriteAssetFixture(workspace.Work() / "graph.conf", kConfigText);
    request.at("supportFiles") = Json::array({{{"source", "graph.conf"}, {"path", "legal.conf"}, {"role", "config"}}});
    WriteAssetFixture(path, request.dump());
    constexpr std::string_view kConfigBatch = "abcdef1234567890000000000000000a";
    const auto staged = Stage(path, kConfigBatch);
    ASSERT_EQ(staged.Exit, 0) << staged.Stderr;
    const auto config = workspace.Work() / "Build/Stage/Batches" / kConfigBatch / "Payload/legal.conf";
    EXPECT_EQ(ReadCookFile(config), kConfigText);
}
} // namespace
} // namespace pg::build::test
