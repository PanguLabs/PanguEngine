#include "AssetWorkspace.h"
#include <AssetBudget.h>
#include <AssetEdits.h>
#include <AssetError.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AssetUpdate.h>
#include <AuthorProject.h>
#include <EditorAssetAccess.h>
#include <EditorAssetIndex.h>
#include <PreviewBuildQueue.h>
#include <PreviewWorker.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <semaphore>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace pg::editor
{
// 不依赖文件系统通知时序。在末轮扫描已经结束且主线程尚未取回时修改文件。
struct PreviewMonitorTestAccess
{
    static bool AtDelivery(PreviewMonitor& monitor)
    {
        if (!monitor.Candidate || !monitor.Queue.Idle())
        {
            return false;
        }
        monitor.Changes.reset();
        return true;
    }
    static bool Scanned(PreviewMonitor& monitor)
    {
        return monitor.Pending && monitor.Pending->Fingerprint.empty() && monitor.Queue.Idle();
    }
    static bool Pending(const PreviewMonitor& monitor) { return monitor.Pending.has_value(); }
    static bool Checking(const PreviewMonitor& monitor) { return monitor.Candidate.has_value(); }
};

namespace
{
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using asset_tools::test::WriteAssetFixture;

template <class Predicate>
bool Eventually(Predicate predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

PreviewRequest Request(std::uint64_t revision)
{
    PreviewRequest request;
    request.Project = "same/project";
    request.Revision = revision;
    request.Fingerprint = revision == 1 ? "A" : "B";
    request.Tools.Target = "windows-x64-debug-modular";
    return request;
}

PreviewResult Echo(const PreviewStamp& stamp)
{
    PreviewResult result{};
    result.Stamp = stamp;
    return result;
}

TEST(PreviewQueue, NewestOnly)
{
    struct Gates
    {
        std::atomic<unsigned> Started{0};
        std::counting_semaphore<2> Release{0};
    };
    const auto gates = std::make_shared<Gates>();
    PreviewBuildQueue queue(
        [gates](const PreviewRequest&, const PreviewStamp& stamp)
        {
            ++gates->Started;
            if (stamp.Attempt < 3)
            {
                EXPECT_TRUE(gates->Release.try_acquire_for(10s));
            }
            auto result = Echo(stamp);
            if (stamp.Attempt == 4)
            {
                result.Stamp.Target = "windows-x64-debug-monolithic";
            }
            return result;
        });
    ASSERT_TRUE(queue.Submit(Request(1)));
    const auto second = queue.Submit(Request(2));
    ASSERT_TRUE(second);
    ASSERT_TRUE(Eventually([&] { return gates->Started == 2; }));
    const auto submitted = queue.Submit(Request(2));
    ASSERT_TRUE(submitted);
    const auto& retry = *submitted;
    EXPECT_NE(second->Batch, retry.Batch);
    std::optional<PreviewResult> result;
    ASSERT_TRUE(Eventually(
        [&]
        {
            result = queue.TakeCurrent();
            return result.has_value();
        }));
    ASSERT_TRUE(result);
    if (!result)
    {
        return;
    }
    EXPECT_EQ(result->Stamp.Attempt, retry.Attempt);
    EXPECT_EQ(result->Stamp, retry);
    gates->Release.release(2);
    ASSERT_TRUE(Eventually([&] { return queue.Idle(); }));
    EXPECT_FALSE(queue.TakeCurrent());
    ASSERT_TRUE(queue.Submit(Request(2)));
    ASSERT_TRUE(Eventually([&] { return queue.Idle(); }));
    EXPECT_FALSE(queue.TakeCurrent());
}

TEST(PreviewQueue, CloseAndReopen)
{
    struct Probe
    {
        std::atomic<unsigned> Children{0};
        std::atomic<unsigned> Starts{0};
    };
    auto probe = std::make_shared<Probe>();
    auto pin = std::make_shared<int>();
    const std::weak_ptr<int> watch = pin;
    PreviewBuildQueue old(
        [probe, pin = std::move(pin)](const PreviewRequest& request, const PreviewStamp& stamp)
        {
            ++probe->Starts;
            ++probe->Children;
            EXPECT_TRUE(Eventually([&] { return request.Stop.stop_requested(); }));
            --probe->Children;
            return Echo(stamp);
        });
    auto previous = old.Submit(Request(1));
    ASSERT_TRUE(previous);
    for (unsigned i = 1; i < 6; ++i)
    {
        ASSERT_TRUE(old.Submit(Request(1)));
    }
    ASSERT_TRUE(Eventually([&] { return probe->Children == 3; }));
    old.BeginClose();
    EXPECT_FALSE(old.Submit(Request(1)));
    PreviewBuildQueue current([](const PreviewRequest&, const PreviewStamp& stamp) { return Echo(stamp); });
    const auto submitted = current.Submit(Request(1));
    ASSERT_TRUE(submitted);
    EXPECT_NE(previous->Session, submitted->Session);
    ASSERT_TRUE(old.Drain());
    unsigned oldCallbacks{};
    if (old.TakeCurrent())
    {
        ++oldCallbacks;
    }
    std::optional<PreviewResult> result;
    ASSERT_TRUE(Eventually(
        [&]
        {
            result = current.TakeCurrent();
            return result.has_value();
        }));
    if (!result)
    {
        return;
    }
    EXPECT_EQ(result->Stamp, *submitted);
    const auto liveChildren = probe->Children.load();
    const auto livePins = watch.use_count();
    EXPECT_EQ(oldCallbacks, 0U);
    EXPECT_EQ(liveChildren, 0U);
    EXPECT_EQ(probe->Starts.load(), 3U);
    EXPECT_EQ(livePins, 0U);
}

TEST(PreviewQueue, NewSession)
{
    const auto entered = std::make_shared<std::binary_semaphore>(0);
    const auto release = std::make_shared<std::binary_semaphore>(0);
    PreviewBuildQueue queue(
        [entered, release](const PreviewRequest&, const PreviewStamp& stamp)
        {
            if (stamp.Attempt == 1)
            {
                entered->release();
                EXPECT_TRUE(release->try_acquire_for(10s));
            }
            return Echo(stamp);
        });
    const auto previous = queue.Submit(Request(1));
    ASSERT_TRUE(previous);
    ASSERT_TRUE(entered->try_acquire_for(10s));
    queue.NewSession();
    const auto current = queue.Submit(Request(1));
    ASSERT_TRUE(current);
    EXPECT_NE(current->Session, previous->Session);
    EXPECT_EQ(current->Revision, previous->Revision);
    ASSERT_TRUE(Eventually(
        [&]
        {
            const auto next = queue.TakeCurrent();
            return next && next->Stamp == *current;
        }));
    release->release();
    ASSERT_TRUE(Eventually([&] { return queue.Idle(); }));
    EXPECT_FALSE(queue.TakeCurrent());
}

void Prepare(const fs::path& project, const std::string& projectId)
{
    WriteAssetFixture(project / "Project.toml", "[project]\nname='Queue'\nid='" + projectId + "'\n");
    WriteAssetFixture(project / "AssetStage.json", R"({
        "version":1,
        "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
        "owners":[{"domain":"Project","id":"game"}],
        "initialMappings":[],"cook":{"roots":["00000000000000000000000000001000"]},
        "cache":{"mode":"disabled"},"exportedTags":[],"raw":[],"strategy":"shipping",
        "window":{"title":"Queue","width":640,"height":480,"mode":"Windowed","resizable":true}
    })");
    WriteAssetFixture(
        project / "Assets/Nested/empty.scene",
        R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[],"placements":[],"overrides":[]})");
}

[[nodiscard]] std::string NewProjectId()
{
    return std::format("{:032x}", std::chrono::steady_clock::now().time_since_epoch().count());
}

TEST(PreviewQueue, ColdMeshReceipt)
{
    const auto id = NewProjectId();
    std::error_code error;
    const auto project = fs::current_path(error) / id;
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Prepare(project, id));
    const auto tools = ConfiguredPreviewTools();
    const auto meshes = tools.EngineRoot / "Projects/OriginGame/Assets/Meshes";
    const auto nested = project / "Assets/Nested";
    for (const auto* name : {"wall.gltf", "wall-data.bin"})
    {
        ASSERT_TRUE(fs::copy_file(meshes / name, nested / name, error)) << error.message();
    }
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        nested / "wall.gltf.meta",
        R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})"));
    // Forge 的冷转换可向标准错误输出进度，成功回执必须只从标准输出解析。
    PreviewMonitor monitor(project, "AssetStage.json", tools);
    const asset_tools::ProductId mesh{.Asset = {.Low = 0x4000}};
    EditorAssetIndex assets;
    std::optional<PreviewResult> result;
    ASSERT_TRUE(Eventually(
        [&]
        {
            result = monitor.Pump(assets, 1, std::span{&mesh, 1U}, false);
            return result || !monitor.Diagnostic().empty();
        }));
    if (!result)
    {
        FAIL() << monitor.Diagnostic();
    }
    EXPECT_TRUE(result->Products.contains(mesh));
    EXPECT_TRUE(monitor.ValidateDelivery(assets, *result));
    EXPECT_TRUE(monitor.Close());
}

TEST(PreviewQueue, PolicyRefresh)
{
    const auto id = NewProjectId();
    std::error_code error;
    const auto project = fs::current_path(error) / id;
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Prepare(project, id));
    PreviewMonitor monitor(project, "AssetStage.json", ConfiguredPreviewTools());
    EditorAssetIndex assets;
    const auto tick = [&] { return monitor.Pump(assets, 1, {}, false); };
    ASSERT_TRUE(Eventually([&] { return tick().has_value(); })) << monitor.Diagnostic();
    const auto epoch = assets.Epoch();
    std::ofstream policy(project / "AssetStage.json", std::ios::app);
    policy << "\n";
    policy.close();
    ASSERT_TRUE(policy.good());
    ASSERT_NE(assets.Author(), nullptr);
    ASSERT_FALSE(assets.Author()->InputsUnchanged());
    monitor.Wake();
    ASSERT_FALSE(tick());
    ASSERT_TRUE(Eventually([&] { return PreviewMonitorTestAccess::Scanned(monitor); }));
    EXPECT_FALSE(tick());
    EXPECT_FALSE(PreviewMonitorTestAccess::Pending(monitor));
    EXPECT_GT(assets.Epoch(), epoch);
    EXPECT_TRUE(assets.Author()->InputsUnchanged());
    SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_TRUE(workspace.BindAssetEditHost(project));
    const auto plan = PlanAssetEdit(assets, workspace,
                                    {
                                        .Operation = AssetEditOperation::kCopy,
                                        .Source = "/Game/nested/empty.scene",
                                        .Target = "/Game/copied.scene",
                                        .Expected = {.Low = 0x1000},
                                    });
    ASSERT_TRUE(plan) << plan.error().Code();
    ASSERT_TRUE(ApplyAssetEdit(assets, workspace, *plan));
    EXPECT_NE(assets.FindEntry("/Game/copied.scene"), nullptr);
    EXPECT_TRUE(monitor.Close());
}

TEST(PreviewQueue, DeliveryInputs)
{
    enum class Change : std::uint8_t
    {
        kAsset,
        kMembership,
        kAuxiliary,
    };
    for (const auto change : {Change::kAsset, Change::kMembership, Change::kAuxiliary})
    {
        const auto id = NewProjectId();
        std::error_code error;
        const auto project = fs::current_path(error) / id;
        ASSERT_FALSE(error);
        ASSERT_NO_FATAL_FAILURE(Prepare(project, id));
        const auto nested = project / "Assets/Nested";
        if (change == Change::kAuxiliary)
        {
            WriteAssetFixture(nested / "mesh.gltf",
                              R"({"asset":{"version":"2.0"},"buffers":[{"uri":"data.bin","byteLength":4}]})");
            WriteAssetFixture(
                nested / "mesh.gltf.meta",
                R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})");
            WriteAssetFixture(nested / "data.bin", "data");
        }
        PreviewMonitor monitor(project, "AssetStage.json", ConfiguredPreviewTools());
        EditorAssetIndex assets;
        const auto tick = [&] { return monitor.Pump(assets, 1, {}, false); };
        ASSERT_TRUE(Eventually(
            [&]
            {
                if (PreviewMonitorTestAccess::AtDelivery(monitor))
                {
                    return true;
                }
                if (!PreviewMonitorTestAccess::Checking(monitor))
                {
                    EXPECT_FALSE(tick());
                }
                return false;
            }))
            << monitor.Diagnostic();
        if (change == Change::kMembership)
        {
            WriteAssetFixture(nested / "new-member.txt", "new");
        }
        else if (change == Change::kAuxiliary)
        {
            ASSERT_FALSE(std::ranges::contains(assets.Disk().Snapshot->ObservedFiles(), "/Game/nested/data.bin",
                                               &asset_tools::FileRecord::Key));
            ASSERT_FALSE(assets.Disk().Snapshot->FindFileUsers("/Game/nested/data.bin").empty());
            WriteAssetFixture(nested / "data.bin", "edit");
        }
        else
        {
            std::ofstream file(nested / "empty.scene", std::ios::app);
            file << " ";
            file.close();
            ASSERT_TRUE(file.good());
        }
        EXPECT_FALSE(tick()) << static_cast<unsigned>(change);
        EXPECT_TRUE(assets.Disk().Stale);
        EXPECT_FALSE(monitor.Diagnostic().empty());
        EXPECT_TRUE(monitor.Close());
    }
}

struct DeferredStage final : EditorAssetAccess
{
    unsigned Calls{};
    [[nodiscard]] pg::Result<asset::UpdateReport> Accept(const PreviewResult& result,
                                                         asset::UpdateReason reason) override
    {
        EXPECT_EQ(reason, asset::UpdateReason::kRefresh);
        EXPECT_TRUE(IsCurrent(result));
        if (++Calls == 1)
        {
            return std::unexpected(asset::MakeAssetError(asset::AssetError::kBusy));
        }
        return asset::UpdateReport{};
    }
    [[nodiscard]] ProductState Check(asset_tools::ProductId /*product*/,
                                     std::string_view /*fingerprint*/) const override
    {
        return {};
    }
    [[nodiscard]] asset::AssetStats Inspect() const override { return {}; }
    [[nodiscard]] pg::Status Close() override { return {}; }
};

TEST(PreviewQueue, MissingToolRecovery)
{
    std::error_code error;
    const auto projectId = NewProjectId();
    const auto project = fs::current_path(error) / projectId;
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Prepare(project, projectId));
    const auto scenePath = project / "Assets/Nested/empty.scene";
    auto tools = ConfiguredPreviewTools();
    const auto original = tools.BuildTool;
    tools.BuildTool = project.parent_path() / ("Tool " + projectId) / original.filename();
    PreviewMonitor monitor(project, "AssetStage.json", tools);
    EditorAssetIndex assets;
    auto tick = [&] { return monitor.Pump(assets, 1, {}, false); };
    ASSERT_TRUE(Eventually([&] { return tick().has_value() || !monitor.Diagnostic().empty(); }));
    ASSERT_TRUE(monitor.Diagnostic().contains("missing")) << monitor.Diagnostic();
    const auto* entry = assets.FindEntry("/Game/nested/empty.scene");
    ASSERT_NE(entry, nullptr);
    const auto scene = entry->Id;
    ASSERT_TRUE(scene.IsValid());
    SceneWorkspace workspace(scene::BuiltinSceneSchema());
    ASSERT_TRUE(workspace.Register(scene, scenePath, scene::DocumentKind::kScene));
    ASSERT_TRUE(workspace.Open(scene, scenePath));
    const scene::DocumentNode node{.Id = {.Low = 42}, .Name = "Edited", .Parent = {}, .Components = {}};
    ASSERT_TRUE(
        workspace.Apply({.Document = scene, .Operations = {{.Document = scene, .Change = RestoreNode{.Node = node}}}}));
    ASSERT_TRUE(workspace.IsDirty(scene));
    ASSERT_TRUE(workspace.Save(scene));
    ASSERT_FALSE(workspace.IsDirty(scene));
    fs::create_directories(tools.BuildTool.parent_path(), error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::copy_file(original, tools.BuildTool, error)) << error.message();
    monitor.Wake();
    std::optional<PreviewResult> accepted;
    ASSERT_TRUE(Eventually(
        [&]
        {
            accepted = tick();
            return accepted.has_value();
        }))
        << monitor.Diagnostic();
    if (!accepted)
    {
        return;
    }
    EXPECT_EQ(accepted->Stamp.Target, tools.Target);
    EXPECT_EQ(asset_tools::FormatAssetId(accepted->ProjectId), projectId);
    EXPECT_TRUE(accepted->Products.contains({.Asset = scene}));
    EXPECT_TRUE(fs::is_directory(accepted->Payload, error));
    std::ifstream entryFile(accepted->Payload / "Current.json", std::ios::binary);
    const std::string entryBytes{std::istreambuf_iterator<char>{entryFile}, {}};
    EXPECT_TRUE(VerifyPreviewPublication(*accepted, std::as_bytes(std::span{entryBytes})));
    EXPECT_TRUE(monitor.IsCurrent(accepted->Stamp));
    EXPECT_TRUE(monitor.Diagnostic().empty());
    // 在相同内容上前进、撤销并复扫，缺少工具也不应再次启动 Cook。
    ASSERT_TRUE(fs::remove(tools.BuildTool, error));
    DeferredStage stage;
    PreviewDelivery delivery;
    const auto current = [&](const PreviewResult& value)
    { return value.Stamp == accepted->Stamp && monitor.ValidateDelivery(assets, value); };
    const auto blocked = delivery.Pump(stage, accepted, 1, current);
    ASSERT_TRUE(blocked && !*blocked);
    for (unsigned i = 0; i < 8; ++i)
    {
        EXPECT_FALSE(delivery.Pump(stage, tick(), 1, current));
    }
    EXPECT_EQ(stage.Calls, 1U);
    delivery.ConsumerExited();
    const auto retry = delivery.Pump(stage, tick(), 1, current);
    ASSERT_TRUE(retry && *retry);
    EXPECT_EQ(stage.Calls, 2U);
    EXPECT_FALSE(delivery.Pump(stage, tick(), 2, current));
    stage.Calls = 0;
    ASSERT_TRUE(delivery.Pump(stage, accepted, 2, current));
    const auto revision = assets.Epoch();
    assets.Invalidate();
    EXPECT_FALSE(delivery.Pump(stage, {}, 3, current));
    EXPECT_EQ(stage.Calls, 1U);
    ASSERT_TRUE(Eventually(
        [&]
        {
            EXPECT_FALSE(monitor.Pump(assets, 2, {}, true));
            return !assets.Disk().Stale && assets.Epoch() > revision;
        }));
    for (unsigned i = 0; i < 80; ++i)
    {
        EXPECT_FALSE(monitor.Pump(assets, 3, {}, false));
        std::this_thread::sleep_for(2ms);
    }
    EXPECT_TRUE(monitor.Diagnostic().empty());
    // 等长改写并恢复时间戳，未发目录事件也须由补扫发现。
    const auto before = fs::last_write_time(scenePath, error);
    ASSERT_FALSE(error);
    std::ifstream input(scenePath, std::ios::binary);
    std::string bytes(std::istreambuf_iterator<char>{input}, {});
    input.close();
    const auto fields = bytes.find("Edited");
    ASSERT_NE(fields, std::string::npos);
    bytes.replace(fields, 6, "Second");
    WriteAssetFixture(scenePath, bytes);
    fs::last_write_time(scenePath, before, error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(Eventually(
        [&]
        {
            EXPECT_FALSE(monitor.Pump(assets, 3, {}, false));
            return monitor.Diagnostic().contains("missing");
        }))
        << monitor.Diagnostic();
    EXPECT_TRUE(monitor.Close());
}
} // namespace
} // namespace pg::editor
