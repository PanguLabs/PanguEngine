#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "OriginFixture.h"
#include "PathEncoding.h"
#include "PreviewStage.h"
#include "StageBatch.h"
#include "StageCommand.h"

#include <AssetCookSession.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <DerivedDataKey.h>
#include <DirectoryLink.h>
#include <TestWorkspace.h>
#include <array>
#include <chrono>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::build::test
{
namespace
{
TEST(PreviewStage, IsolatedReceipt)
{
    std::error_code error;
    const auto base = fs::current_path(error);
    ASSERT_FALSE(error);
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto workspaceRoot = pg::test::CreateTestWorkspace(base, std::to_string(stamp));
    ASSERT_TRUE(workspaceRoot);
    const auto& root = *workspaceRoot;
    const auto project = root / "Origin";
    const auto id = NewFixtureId();
    ASSERT_NO_FATAL_FAILURE(CopyFormalOrigin(project, id));
    const auto policy = project / "AssetStage.json";
    auto saved = Json::parse(ReadCookFile(policy), nullptr, false);
    ASSERT_TRUE(saved.is_object());
    // 轻量组只选已保存的输入映射，内存另选一个不依赖 Forge 的磁盘场景。
    saved.at("cook").at("roots") = Json::array({"00000000000000000000000000003000"});
    WriteAssetFixture(policy, saved.dump());
    const auto extra = project / "Assets/Scenes/extra.scene";
    const auto scene = std::string(kEmptyScene);
    constexpr std::string_view kExtraId = "00000000000000000000000000001001";
    WriteAssetFixture(extra, std::string(scene).replace(scene.find("00000000000000000000000000001000"), 32, kExtraId));

    const fs::path build{PANGU_PREVIEW_TEST_ROOT};
    const auto shipping = root / "Build/Game";
    WriteAssetFixture(shipping / "entry.json", "previous");
    AssetTree shippingBefore;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(shipping, shippingBefore));
    const auto target = PreviewHostTarget() + "-debug";
    const auto path = [](const fs::path& file) { return plugin::PathToUtf8(file, true); };
    const auto request = root / "request.json";
    const auto receipt = root / "receipt.json";
    const auto make = [&](std::string_view batch)
    {
        const auto workspace = build / "EditorPreview" / id / target / batch;
        return Json{
            {"projectRoot", path(project)},
            {"engineRoot", path(root)},
            {"projectId", id},
            {"buildRoot", path(build)},
            {"workRoot", path(workspace / "Stage")},
            {"destination", path(workspace / "Delivery")},
            {"layout", "bundle"},
            {"strategy", "development"},
            {"tools", Json::object()},
            {"target", kPreviewPlatform},
            {
                "targetId",
                {
                    {"platform", kPreviewPlatform},
                    {"architecture", kPreviewArchitecture},
                    {"configuration", "Debug"},
                },
            },
            {"supportFiles", Json::array()},
            {"previewRoots", Json::array({kExtraId})},
        };
    };
    const auto requestText = path(request);
    const auto receiptText = path(receipt);
    const auto run = [&](const Json& graph, std::string_view batch, bool success)
    {
        WriteAssetFixture(request, Json{{"version", 1}, {"policy", path(policy)}, {"buildGraph", graph}}.dump());
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        const auto exit = RunPreviewStage(std::array<std::string_view, 4>{"--request", requestText, "--batch", batch});
        const auto out = testing::internal::GetCapturedStdout();
        const auto error = testing::internal::GetCapturedStderr();
        EXPECT_EQ(exit == 0, success) << error;
        EXPECT_EQ(error.empty(), success) << error;
        EXPECT_EQ(out.empty(), !success);
        return Json::parse(out, nullptr, false);
    };
    const auto batch = NewFixtureId();
    const auto graph = make(batch);
    for (const bool extra : {true, false})
    {
        const auto misrouted = NewFixtureId();
        auto preview = make(misrouted);
        if (!extra)
        {
            preview.erase("previewRoots");
        }
        WriteAssetFixture(request, Json{{"version", 1}, {"policy", path(policy)}, {"buildGraph", preview}}.dump());
        const auto rejected = RunStageRequest(request, misrouted);
        EXPECT_FALSE(rejected);
        EXPECT_FALSE(fs::exists(build / "EditorPreview" / id / target / misrouted, error));
        ASSERT_FALSE(error);
    }
    const Json rejected{
        {"strategy", "shipping"},        {"layout", "desktop"}, {"workRoot", path(root / "outside")},
        {"destination", path(shipping)}, {"target", "Android"},
    };
    for (const auto& [key, value] : rejected.items())
    {
        auto invalid = graph;
        invalid.at(key) = value;
        run(invalid, batch, false);
    }
    auto implicit = graph;
    implicit.erase("strategy");
    run(implicit, batch, false);
    auto wrongTarget = graph;
    wrongTarget.at("target") = "Android";
    wrongTarget.at("targetId").at("platform") = "Android";
    const auto foreign =
        build / "EditorPreview" / id / ("android-" + std::string(kPreviewArchitecture) + "-debug") / batch;
    wrongTarget.at("workRoot") = path(foreign / "Stage");
    wrongTarget.at("destination") = path(foreign / "Delivery");
    run(wrongTarget, batch, false);
    auto redirected = graph;
    const auto outside = root / "not-host-build";
    redirected.at("buildRoot") = path(outside);
    const auto redirectedBatch = outside / "EditorPreview" / id / target / batch;
    redirected.at("workRoot") = path(redirectedBatch / "Stage");
    redirected.at("destination") = path(redirectedBatch / "Delivery");
    run(redirected, batch, false);
    EXPECT_FALSE(fs::exists(outside, error));
    ASSERT_FALSE(error);
    const auto alias = build / "EditorPreview" / id / target;
    fs::create_directories(alias.parent_path(), error);
    ASSERT_FALSE(error);
    ASSERT_FALSE(pg::test::CreateDirectoryLink(shipping, alias));
    run(graph, batch, false);
    ASSERT_TRUE(fs::remove(alias, error)) << error.message();
    const std::string zero(32, '0');
    run(make(zero), zero, false);
    const auto first = run(graph, batch, true);
    ASSERT_TRUE(first.is_object());
    EXPECT_EQ(first.at("version"), 1);
    EXPECT_EQ(first.at("batch"), batch);
    EXPECT_EQ(first.at("receipt").at("batch"), batch);
    EXPECT_EQ(first.at("products").size(), 2U);
    WriteAssetFixture(receipt, first.at("receipt").dump());
    const auto verify = [&](std::string_view expected)
    {
        return RunVerifyStage(
            std::array<std::string_view, 6>{"--request", requestText, "--batch", expected, "--receipt", receiptText});
    };
    EXPECT_EQ(verify(batch), 0);
    auto foreignDestination = graph;
    foreignDestination.at("destination") = path(shipping);
    WriteAssetFixture(request,
                      Json{{"version", 1}, {"policy", path(policy)}, {"buildGraph", foreignDestination}}.dump());
    EXPECT_NE(verify(batch), 0);
    run(graph, batch, false);
    const auto next = NewFixtureId();
    const auto author = ReadAuthorProject(project / "Project.toml", policy, kPreviewPlatform);
    ASSERT_TRUE(author);
    const auto scan = AssetRegistry{}.Refresh(author->Scan());
    ASSERT_TRUE(scan.Snapshot);
    const std::array roots{ProductId{.Asset = {.Low = 0x1001}}};
    const auto fingerprint = PreviewFingerprint(*author, *scan.Snapshot, roots);
    ASSERT_TRUE(fingerprint);
    EXPECT_EQ(first.at("fingerprint"), *fingerprint);
    EXPECT_NE(PreviewFingerprint(*author, *scan.Snapshot, {}), fingerprint);
    WriteAssetFixture(extra, ReadCookFile(extra) + "\n");
    const auto second = run(make(next), next, true);
    ASSERT_TRUE(second.is_object());
    EXPECT_NE(first.at("inputManifestHash"), second.at("inputManifestHash"));
    EXPECT_NE(first.at("fingerprint"), second.at("fingerprint"));
    EXPECT_EQ(first.at("catalogHash"), second.at("catalogHash"));
    EXPECT_NE(verify(next), 0);
    // 使用真实暂存交接点，在 Cook 已完成、部署描述尚未提交时改变挂载集合。
    for (const bool add : {true, false})
    {
        const auto changed = NewFixtureId();
        const auto changedGraph = make(changed);
        WriteAssetFixture(request, Json{{"version", 1}, {"policy", path(policy)}, {"buildGraph", changedGraph}}.dump());
        PreviewEvidence preview;
        CookReport report;
        bool invoked = false;
        const auto failed = WithStageRequest(
            request, changed,
            [&](const StageRequest& stage, const StageView& view) -> ddc::Result<void>
            {
                invoked = true;
                const auto busy = BeginCook(stage.Cook.Scan, root / "OtherDestination");
                EXPECT_FALSE(busy);
                if (!busy)
                {
                    EXPECT_EQ(busy.error().Location, "writer.lock");
                }
                const auto file = project / "Assets/appeared.txt";
                if (add)
                {
                    WriteAssetFixture(file, "new");
                }
                else
                {
                    EXPECT_TRUE(fs::remove(file, error));
                }
                const auto prepared = PrepareBatch(view, stage);
                if (!prepared)
                {
                    return std::unexpected(prepared.error());
                }
                return {};
            },
            &report, &preview);
        ASSERT_TRUE(invoked);
        ASSERT_FALSE(failed);
        EXPECT_TRUE(failed.error().Reason.contains("挂载成员集合")) << failed.error().Reason;
    }
    AssetTree shippingAfter;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(shipping, shippingAfter));
    EXPECT_EQ(shippingBefore, shippingAfter);
    EXPECT_EQ(ReadCookFile(policy), saved.dump());
}
} // namespace
} // namespace pg::build::test
