#include "../Support/AssetRegistryFixture.h"
#include "AssetFixture.h"
#include "EditorStage.h"
#include "EditorStageFixture.h"
#include "RenderFixture.h"
#include "RenderSceneStore.h"
#include "RenderWorldFixture.h"
#include <AssetBudget.h>
#include <AssetInspector.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetUpdate.h>
#include <AuthorProject.h>
#include <EditorAssetAccess.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <PlaySnapshot.h>
#include <PreviewBuildQueue.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace
{
TEST_F(EditorStage, SharedHost)
{
    EXPECT_EQ(Stage.Inspect().Domain, 0U);
    const auto invalid = Publish(4);
    Write(invalid.Payload / "Current.json", "{}");
    EXPECT_FALSE(Stage.Accept(invalid, UpdateReason::kRefresh));
    EXPECT_EQ(Stage.Inspect().Domain, 0U);
    const auto first = Publish(1);
    const auto oldBatch = first.Stamp.Batch;
    ASSERT_TRUE(Stage.Accept(first, UpdateReason::kRefresh));
    auto& manager = Stage.Assets()->Manager();
    const auto opened = manager.Inspect();
    {
        const AssetRef<app::TextureAsset> wall(Id(6));
        const AssetRef<app::TextureAsset> tile(Id(8));
        const auto one = manager.OpenClient();
        const auto two = manager.OpenClient();
        ASSERT_TRUE(one && two);
        unsigned calls{};
        auto left = wall.LoadAsync(manager, {.Client = *one, .Completion = [] noexcept { ADD_FAILURE(); }});
        auto right = wall.LoadAsync(manager, {.Client = *two, .Completion = [&] noexcept { ++calls; }});
        ASSERT_TRUE(left && right);
        ASSERT_TRUE(manager.CloseClient(*one));
        auto preview = wall.LoadSynchronous(manager);
        ASSERT_TRUE(preview);
        ASSERT_TRUE(manager.Pump(8));
        EXPECT_EQ(calls, 1U);
        EXPECT_FALSE(left->IsActive());
        const auto play = right->Get<app::TextureAsset>();
        ASSERT_TRUE(play);
        EXPECT_EQ(play->Borrow()->Get(), preview->Borrow()->Get());
        const auto wallReads = manager.Inspect().PhysicalReads;
        EXPECT_EQ(wallReads, 1U);
        ASSERT_TRUE(manager.CloseClient(*two));
        const auto held = tile.LoadSynchronous(manager);
        ASSERT_TRUE(held);
        const auto bad = Publish(2, true);
        const auto partial = Stage.Accept(bad, UpdateReason::kRefresh);
        ASSERT_TRUE(partial);
        EXPECT_EQ(partial->Groups.size(), 2U);
        EXPECT_EQ(Stage.Check(Key(kTexture), bad.Products.at(Key(kTexture)).InputHash).Batch, bad.Stamp.Batch);
        const auto rejected = Stage.Check(Key(kMaterial), bad.Products.at(Key(kMaterial)).InputHash);
        const auto newMaterialReady = rejected.Accepted;
        EXPECT_FALSE(newMaterialReady);
        EXPECT_FALSE(rejected.Failures.empty());
        const auto old = Stage.Check(Key(kTile), first.Products.at(Key(kTile)).InputHash);
        EXPECT_TRUE(old.Accepted);
        const auto recoveredTileBatch = old.Batch;
        EXPECT_EQ(recoveredTileBatch, oldBatch);
        EXPECT_FALSE(Stage.Check(Key(kTile), bad.Products.at(Key(kTile)).InputHash).Accepted);
        EXPECT_FALSE(AssetRef<app::MaterialAsset>(Id(5)).LoadSynchronous(manager));
        EXPECT_FALSE(Stage.Check(Key(kSoft), bad.Products.at(Key(kSoft)).InputHash).Accepted);
        EXPECT_FALSE(AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(manager));
        const auto denied = Publish(5, true, false, true);
        EXPECT_FALSE(Stage.Accept(denied, UpdateReason::kRefresh));
        const auto lastWall = Stage.Check(Key(kTexture), bad.Products.at(Key(kTexture)).InputHash);
        EXPECT_TRUE(lastWall.Accepted);
        EXPECT_FALSE(lastWall.Failures.empty());
        EXPECT_EQ(lastWall.Batch, bad.Stamp.Batch);
        EXPECT_EQ(Stage.Check(Key(kTile), {}).Batch, oldBatch);
        const auto fixed = Publish(3);
        ASSERT_TRUE(Stage.Accept(fixed, UpdateReason::kRefresh));
        EXPECT_TRUE(Stage.Check(Key(kMaterial), fixed.Products.at(Key(kMaterial)).InputHash).Accepted);
        EXPECT_TRUE(AssetRef<app::MaterialAsset>(Id(5)).LoadSynchronous(manager));
        const auto busy = Stage.Accept(first, UpdateReason::kRollback);
        ASSERT_TRUE(busy);
        EXPECT_TRUE(Stage.Check(Key(kMaterial), fixed.Products.at(Key(kMaterial)).InputHash).Accepted);
        EXPECT_EQ(Stage.Check(Key(kTile), {}).Batch, fixed.Stamp.Batch);
        ASSERT_TRUE(manager.TryUnload(Id(5)));
        ASSERT_TRUE(Stage.Accept(first, UpdateReason::kRollback));
        EXPECT_EQ(Stage.Check(Key(kTexture), first.Products.at(Key(kTexture)).InputHash).Batch, oldBatch);
        EXPECT_FALSE(Stage.Check(Key(kMaterial), fixed.Products.at(Key(kMaterial)).InputHash).Accepted);
    }
    EXPECT_EQ(opened.InitialBatch, Stage.Inspect().InitialBatch);
    ASSERT_TRUE(Stage.Close());
    const auto managerOpens = Observed().Opens;
    EXPECT_EQ(managerOpens, 1U);
}

TEST_F(EditorStage, GenerationChange)
{
    const auto first = Publish(1);
    ASSERT_TRUE(Stage.Accept(first, UpdateReason::kRefresh));
    const auto update = Publish(2);
    const auto access = renderer::AcquireRenderer(Host);
    ASSERT_TRUE(access);
    auto session = access->TryBorrow();
    ASSERT_TRUE(session);
    ASSERT_TRUE((*session)->Open({}));
    const auto device = (*session)->OverlayDeviceGeneration();
    unsigned checks{};
    editor::PreviewDelivery delivery;
    const auto current = [&](const editor::PreviewResult&)
    {
        if (++checks == 2)
        {
            EXPECT_TRUE((*session)->Reopen({}));
        }
        return (*session)->OverlayDeviceGeneration() == device;
    };
    const auto cancelled = delivery.Pump(Stage, update, device, current);
    ASSERT_TRUE(cancelled && !*cancelled);
    EXPECT_GE(checks, 2U);
    const auto invalidDeviceCommits =
        static_cast<unsigned>(Stage.Check(Key(kTexture), update.Products.at(Key(kTexture)).InputHash).Accepted);
    EXPECT_EQ(invalidDeviceCommits, 0U);
    const auto valid = [&](const editor::PreviewResult& value) { return value.Stamp == update.Stamp; };
    EXPECT_FALSE(delivery.Pump(Stage, {}, device, valid));
    const auto retry = delivery.Pump(Stage, {}, (*session)->OverlayDeviceGeneration(), valid);
    ASSERT_TRUE(retry && *retry);
    EXPECT_TRUE(Stage.Check(Key(kTexture), update.Products.at(Key(kTexture)).InputHash).Accepted);
    delivery.ConsumerExited();
    EXPECT_FALSE(delivery.Pump(Stage, {}, (*session)->OverlayDeviceGeneration(), valid));
    ASSERT_TRUE((*session)->Close());
    ASSERT_TRUE(Stage.Close());
    ASSERT_EQ(Observed().Opens, 1U);
    const auto closedHolders = Observed().ClosedHolders;
    EXPECT_EQ(closedHolders, 0U);
    EXPECT_FALSE(Stage.Accept(first, UpdateReason::kRollback));
}

using PlaySnapshot = EditorStage;

TEST_F(PlaySnapshot, RejectedDependencies)
{
    using asset_tools::test::ReplaceFixtureValue;
    const auto project = fs::current_path() / "Author";
    const auto root = project / "Assets";
    const auto sceneFile = root / "origin.scene";
    const auto prefabFile = root / "panel.prefab";
    Write(project / "Project.toml", std::format("[project]\nid='{}'\n", kIdentity.ProjectId));
    Write(project / "AssetStage.json",
          R"({"version":1,"mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
      "owners":[{"id":"game","domain":"Project"}],"initialMappings":[],"cook":{"roots":[]}})");
    Write(sceneFile,
          ReplaceFixtureValue(asset_tools::test::kOriginScene, "00000000000000000000000000006001", kMaterial));
    const auto panel = ReplaceFixtureValue(asset_tools::test::kOriginPanel, "00000000000000000000000000004000", kMesh);
    Write(prefabFile, ReplaceFixtureValue(panel, "00000000000000000000000000006000", kMaterial));
    Write(root / "wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"wall.bin","byteLength":4}]})");
    Write(root / "wall.bin", "data");
    Write(root / "wall.gltf.meta",
          Json{{"version", 1}, {"asset", kMesh}, {"importer", "StaticMesh"}, {"settings", Json::object()}}.dump());
    Write(root / "tile.png", "tile");
    Write(
        root / "tile.png.meta",
        Json{{"version", 1}, {"asset", kTile}, {"importer", "BaseColorTexture"}, {"settings", Json::object()}}.dump());
    Write(root / "tile.material", Json{{"version", 1}, {"asset", kMaterial}, {"baseColorTexture", kTile}}.dump());
    const auto policy =
        asset_tools::ReadAuthorProject(project / "Project.toml", project / "AssetStage.json", "Windows");
    ASSERT_TRUE(policy);
    editor::EditorAssetIndex index;
    ASSERT_TRUE(index.RefreshAuthor(*policy));
    editor::SceneWorkspace workspace(scene::BuiltinSceneSchema());
    workspace.BindAuthorIndex(index);
    constexpr scene::AssetId kRoot{.Low = 0x1000};
    ASSERT_TRUE(workspace.Register(kRoot, sceneFile, scene::DocumentKind::kScene));
    ASSERT_TRUE(workspace.Register({.Low = 0x2000}, prefabFile, scene::DocumentKind::kPrefab));
    editor::PreviewDelivery delivery;
    const auto accept = [&](editor::PreviewResult next)
    {
        const auto report =
            delivery.Pump(Stage, std::move(next), 1, [](const editor::PreviewResult&) { return true; }, &index);
        ASSERT_TRUE(report && *report);
    };
    ASSERT_NO_FATAL_FAILURE(accept(Publish(2, false, true)));
    std::string diagnostic;
    ASSERT_TRUE(editor::PreparePlay(workspace, kRoot, index, Stage, editor::PlayPolicy::kStrict, diagnostic))
        << diagnostic;
    const auto held = AssetRef<app::TextureAsset>(Id(8)).LoadSynchronous(Stage.Assets()->Manager());
    ASSERT_TRUE(held);
    ASSERT_NO_FATAL_FAILURE(accept(Publish(3, true, true)));
    EXPECT_FALSE(Stage.Check(Key(kTile), {}).Failures.empty());
    EXPECT_FALSE(editor::PreparePlay(workspace, kRoot, index, Stage, editor::PlayPolicy::kStrict, diagnostic));
    EXPECT_TRUE(diagnostic.contains("tile.png")) << diagnostic;
    EXPECT_FALSE(editor::PreparePlay(workspace, kRoot, index, Stage, editor::PlayPolicy::kAllowFallback));
    ASSERT_NO_FATAL_FAILURE(accept(Publish(4, false, true)));
    EXPECT_TRUE(editor::PreparePlay(workspace, kRoot, index, Stage));
}

TEST_F(PlaySnapshot, InspectHardFailure)
{
    // 首次冷读就损坏，父材质尚未拥有已加载的子边。
    ASSERT_TRUE(Stage.Accept(Publish(2, true), UpdateReason::kRefresh));
    auto& manager = Stage.Assets()->Manager();
    const auto client = manager.OpenClient();
    ASSERT_TRUE(client);
    const std::string origin = "entity=8.SceneRenderable.Material";
    auto request = manager.LoadAsync({.Id = Id(5), .Kind = "Material", .Origin = origin}, {.Client = *client});
    ASSERT_TRUE(request);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!request->IsComplete())
    {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        ASSERT_TRUE(manager.Pump(8));
        std::this_thread::yield();
    }
    const auto failed = request->InspectItem(0);
    ASSERT_TRUE(failed && failed->Failure);
    ASSERT_EQ(failed->Id, Id(8));
    ASSERT_EQ(failed->Chain.size(), 1U);
    ASSERT_TRUE(manager.CloseClient(*client));
    const auto before = manager.Inspect();
    ASSERT_EQ(before.Failures.size(), 1U);
    EXPECT_EQ(before.Failures.front().Requested.Id, Id(5));
    EXPECT_EQ(before.Failures.front().Requested.Origin, origin);
    ASSERT_EQ(before.Failures.front().Chain.size(), 1U);
    EXPECT_EQ(before.Failures.front().Chain.front().Parent, Id(5));
    EXPECT_EQ(before.Failures.front().Chain.front().Fields, failed->Chain.front().Fields);
    for (unsigned i = 0; i < 10; ++i)
    {
        const auto parent = editor::InspectAsset(Stage, Key(kMaterial));
        const auto child = editor::InspectAsset(Stage, Key(kTile));
        EXPECT_TRUE(std::ranges::contains(parent.Related, Key(kTile)));
        EXPECT_TRUE(std::ranges::contains(child.Related, Key(kMaterial)));
        ASSERT_EQ(parent.LoadFailures.size(), 1U);
        ASSERT_EQ(child.LoadFailures.size(), 1U);
        EXPECT_EQ(parent.LoadFailures.front().Requested.Origin, origin);
        EXPECT_EQ(child.LoadFailures.front().Stage, failed->Stage);
    }
    const auto after = manager.Inspect();
    EXPECT_EQ(after.PhysicalReads, before.PhysicalReads);
    EXPECT_EQ(after.External, before.External);
    EXPECT_EQ(after.Requests, before.Requests);
    EXPECT_EQ(after.Borrows, before.Borrows);
    EXPECT_EQ(after.Dependencies, before.Dependencies);
    // 另一入口命中缓存，不能覆盖早先的 Hard 路径，也不能为重复请求累加记录。
    for (unsigned i = 0; i < 3; ++i)
    {
        EXPECT_FALSE(AssetRef<app::TextureAsset>(Id(8)).LoadSynchronous(manager));
    }
    const auto cached = editor::InspectAsset(Stage, Key(kTile));
    EXPECT_EQ(cached.LoadFailures.size(), 2U);
    EXPECT_EQ(editor::InspectAsset(Stage, Key(kMaterial)).LoadFailures.size(), 1U);
    EXPECT_EQ(manager.Inspect().PhysicalReads, before.PhysicalReads);
    ASSERT_TRUE(Stage.Accept(Publish(3), UpdateReason::kRefresh));
    EXPECT_TRUE(editor::InspectAsset(Stage, Key(kMaterial)).LoadFailures.empty());
}

TEST_F(PlaySnapshot, InspectWithoutHolding)
{
    const auto first = Publish(2);
    ASSERT_TRUE(Stage.Accept(first, UpdateReason::kRefresh));
    auto& manager = Stage.Assets()->Manager();
    const auto material = AssetRef<app::MaterialAsset>(Id(5)).LoadSynchronous(manager);
    ASSERT_TRUE(material);
    const auto next = Publish(3, true);
    ASSERT_TRUE(Stage.Accept(next, UpdateReason::kRefresh));
    const auto before = Stage.Inspect();
    const auto externalBefore = before.External;
    const auto ioBefore = before.PhysicalReads;
    for (unsigned i = 0; i < 12; ++i)
    {
        const auto opened = editor::InspectAsset(Stage, Key(kMaterial));
        ASSERT_EQ(opened.Holders.size(), 1U);
        EXPECT_EQ(opened.Holders.front().Children, (std::vector{Id(8)}));
        EXPECT_EQ(opened.Source.Batch, first.Stamp.Batch);
        EXPECT_GT(opened.Holders.front().Generation, 0U);
        EXPECT_GT(opened.Holders.front().Revision, 0U);
        EXPECT_EQ(opened.Resident, before.ResidentBytes);
        EXPECT_EQ(opened.Peak, before.PeakBytes);
        const auto target = editor::InspectAsset(Stage, Key(kTile));
        EXPECT_FALSE(target.Source.Failures.empty());
        EXPECT_TRUE(std::ranges::contains(target.Related, Key(kMaterial)));
        EXPECT_TRUE(editor::InspectAsset(Stage, Key(kSoft)).Holders.empty());
    }
    const auto after = Stage.Inspect();
    const auto externalAfter = after.External;
    const auto ioAfter = after.PhysicalReads;
    EXPECT_EQ(externalAfter, externalBefore);
    EXPECT_EQ(ioAfter, ioBefore);
    EXPECT_EQ(after.Requests, before.Requests);
    EXPECT_EQ(after.Borrows, before.Borrows);
    EXPECT_EQ(after.Dependencies, before.Dependencies);
}
TEST_F(EditorStage, PublicationProof)
{
    auto first = Publish(1);
    auto wrong = first;
    wrong.Stamp.Batch = std::string(32, 'f');
    EXPECT_FALSE(Stage.Accept(wrong, UpdateReason::kRefresh));
    wrong = first;
    wrong.Products.begin()->second.InputHash = Digest("changed");
    EXPECT_FALSE(Stage.Accept(wrong, UpdateReason::kRefresh));
    wrong = first;
    wrong.ProjectId.Low++;
    EXPECT_FALSE(Stage.Accept(wrong, UpdateReason::kRefresh));
    wrong = first;
    wrong.Stamp.Target = "other";
    EXPECT_FALSE(Stage.Accept(wrong, UpdateReason::kRefresh));
    Write(first.Payload.parent_path() / "deployment.json", "{}");
    EXPECT_FALSE(Stage.Accept(first, UpdateReason::kRefresh));
    EXPECT_EQ(Stage.Inspect().Domain, 0U);
    first = Publish(1);
    ASSERT_TRUE(Stage.Accept(first, UpdateReason::kRefresh));
    const auto next = Publish(2);
    Write(next.Payload.parent_path() / "inputs.json", "{}");
    EXPECT_FALSE(Stage.Accept(next, UpdateReason::kRefresh));
    EXPECT_EQ(Stage.Check(Key(kTexture), {}).Batch, first.Stamp.Batch);
}

TEST_F(EditorStage, VisibleMeshAndUpload)
{
    const auto first = Publish(2, false, true);
    ASSERT_TRUE(Stage.Accept(first, UpdateReason::kRefresh));
    const auto access = renderer::AcquireRenderer(Host);
    ASSERT_TRUE(access);
    auto session = access->TryBorrow();
    ASSERT_TRUE(session);
    auto& rendererSession = **session;
    ASSERT_TRUE(rendererSession.Open({}));
    engine::HostOperationReport report;
    renderer::test::View view;
    ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, report, rendererSession, view));
    view.World->Native().entity().set(scene::SceneRenderable{
        .Mesh = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"}},
        .Material = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(5).Asset.Bytes, .Kind = "Material"}},
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!view.Bridge->Sync(*view.World, rendererSession))
    {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        std::this_thread::yield();
    }
    using renderer::detail::RendererSessionTestAccess;
    auto& backend = RendererSessionTestAccess::FakeBackend(rendererSession);
    const auto& records = *RendererSessionTestAccess::Scenes(rendererSession).Find(view.Scene);
    records.Instances.Visit(
        [&](auto, const auto& instance)
        { backend.Controls().FailReplacement = records.Materials.Find(instance.Material.Key)->Texture; });
    const auto texture = backend.Controls().FailReplacement.value_or(renderer::TextureId{});
    ASSERT_NE(texture, renderer::TextureId{});
    const auto before = backend.TextureContent(texture);
    auto& manager = Stage.Assets()->Manager();
    const AssetRef<app::MaterialAsset> soft(Id(9));
    ASSERT_TRUE(soft.LoadSynchronous(manager));
    ASSERT_TRUE(manager.TryUnload(Id(9)));
    EXPECT_FALSE(std::ranges::contains(manager.Inspect().Holders, Id(10), &AssetHolders::Id));
    const auto next = Publish(3, false, true);
    editor::PreviewDelivery delivery;
    const auto valid = [&](const editor::PreviewResult& value) { return value.Stamp == next.Stamp; };
    const auto partial = delivery.Pump(Stage, next, rendererSession.OverlayDeviceGeneration(), valid);
    ASSERT_TRUE(partial && *partial);
    EXPECT_FALSE(delivery.Pump(Stage, {}, rendererSession.OverlayDeviceGeneration(), valid));
    EXPECT_EQ(Stage.Check(Key(kMesh), {}).Batch, first.Stamp.Batch);
    EXPECT_EQ(Stage.Check(Key(kTile), {}).Batch, first.Stamp.Batch);
    EXPECT_EQ(Stage.Check(Key(kTexture), {}).Batch, next.Stamp.Batch);
    EXPECT_FALSE(Stage.Check(Key(kMesh), {}).Failures.empty());
    EXPECT_FALSE(Stage.Check(Key(kTile), {}).Failures.empty());
    backend.Controls().FailReplacement.reset();
    ASSERT_TRUE(rendererSession.Reopen({}));
    EXPECT_EQ(backend.TextureContent(texture), before);
    EXPECT_EQ(Stage.Check(Key(kPreviousTexture), {}).Batch, first.Stamp.Batch);
    // 重开后，旧 Soft 材质仍只拿身份。失败的改绑不能让它读到新版前一目标。
    {
        const auto material = soft.LoadSynchronous(manager);
        ASSERT_TRUE(material);
        const auto held = material->Borrow();
        ASSERT_TRUE(held);
        EXPECT_EQ((*held)->BaseColor.GetProductId(), Id(10));
        EXPECT_FALSE(std::ranges::contains(manager.Inspect().Holders, Id(10), &AssetHolders::Id));
        const auto old = (*held)->BaseColor.LoadSynchronous(manager);
        ASSERT_TRUE(old);
        EXPECT_EQ((*old->Borrow())->Pixels().front(), std::byte{2});
        const auto wall = AssetRef<app::TextureAsset>(Id(6)).LoadSynchronous(manager);
        ASSERT_TRUE(wall);
        EXPECT_EQ((*wall->Borrow())->Pixels().front(), std::byte{3});
        const auto tile = AssetRef<app::TextureAsset>(Id(8)).LoadSynchronous(manager);
        ASSERT_TRUE(tile);
        EXPECT_EQ((*tile->Borrow())->Pixels().front(), std::byte{2});
    }
    ASSERT_TRUE(view.Bridge->Detach(rendererSession));
    ASSERT_TRUE(rendererSession.DestroyScene(view.Scene));
    view.World.Release();
    view.Bridge.Release();
    ASSERT_TRUE(Host.BeginCloseScope(view.Scope, report));
    ASSERT_TRUE(Host.TryFinishCloseScope(view.Scope, report));
    delivery.ConsumerExited();
    const auto retried = delivery.Pump(Stage, {}, rendererSession.OverlayDeviceGeneration(), valid);
    ASSERT_TRUE(retried && *retried);
    EXPECT_EQ(Stage.Check(Key(kMesh), {}).Batch, next.Stamp.Batch);
    EXPECT_EQ(Stage.Check(Key(kTile), {}).Batch, next.Stamp.Batch);
    EXPECT_EQ(Stage.Check(Key(kPreviousTexture), {}).Batch, next.Stamp.Batch);
    ASSERT_TRUE(rendererSession.Close());
}
} // namespace
} // namespace pg::asset::test
