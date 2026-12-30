#include "AssetFixture.h"
#include "FakeFrameBackend.h"
#include "GraphicsApplication.h"
#include "RenderFixture.h"
#include "RenderSceneStore.h"
#include "RenderWorldFixture.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetModule.h>
#include <AssetRef.h>
#include <Deployment/AssetSourceAdapter.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <GameEntry.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputModule.h>
#include <LogTypes.h>
#include <NativeSurface.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <TaskModule.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace
{
using renderer::RendererSession;
using renderer::detail::RendererSessionTestAccess;

using renderer::test::QueryTestBridge;
using renderer::test::QueryTestRenderer;
using renderer::test::View;

scene::SceneRenderable Panel(unsigned material = 5)
{
    return {
        .Mesh = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"}},
        .Material =
            {
                .Value = {},
                .Product = scene::ResourceProduct{.Asset = Id(material).Asset.Bytes, .Kind = "Material"},
            },
    };
}

struct RenderBinding : testing::Test
{
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    Bundle Files;
    std::unique_ptr<app::HostAssets> Assets;
    module::ScopeBorrow<RendererSession> Session;
    View First;
    View Second;

    std::optional<app::SceneResourceFailure> Failure;

protected:
    void SetUp() override
    {
        const std::array queries{
            task::QueryTaskModule,   QueryAssetModule,  ecs::QueryEcsModule,
            input::QueryInputModule, QueryTestRenderer, app::QueryApplicationModule,
            QueryTestBridge,
        };
        engine::HostStartupConfig config;
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = log::OutputMask::kNone;
        ASSERT_TRUE(Host.Start(config, Report));
        Files.Entry.Catalogs.clear();
        Files.Entry.Install = {};
        Json products = Json::array();
        Json::array_t members;
        const auto add = [&](std::string_view id, std::string_view kind, std::string_view encoding,
                             const std::string& member, const std::string& bytes, Json dependencies = Json::array())
        {
            products.push_back({
                {"asset", id},
                {"subId", 0},
                {"kind", kind},
                {"encoding", encoding},
                {"encodingVersion", 1},
                {"member", member},
                {"dependencies", std::move(dependencies)},
            });
            members.push_back(Member(member, bytes));
            Files.Pack->Files["CompiledAssets/" + member] = AsBytes(bytes);
        };
        constexpr std::string_view kTileMaterial = "07000000000000000000000000000000";
        constexpr std::string_view kTile = "08000000000000000000000000000000";
        constexpr std::string_view kOptional = "09000000000000000000000000000000";
        add(kMesh, "Mesh", "geometry-tf", "Panel.bin", Triangle());
        add(kMaterial, "Material", "material-recipe", "Wall.recipe",
            Cbor({"PGMATERIAL", 1U, kMaterial, {kTexture, 0U, 7U, 0U, 0U, 0U}}),
            Json::array({Edge(kTexture, "Texture", true)}));
        add(kTexture, "Texture", "dds", "Wall.tex", Dds());
        add(kTileMaterial, "Material", "material-recipe", "Tile.recipe",
            Cbor({"PGMATERIAL", 1U, kTileMaterial, {kTile, 0U, 7U, 0U, 0U, 0U}}),
            Json::array({Edge(kTile, "Texture", true)}));
        add(kTile, "Texture", "dds", "Tile.tex", Dds());
        add(kOptional, "Material", "material-recipe", "Optional.recipe",
            Cbor({"PGMATERIAL", 1U, kOptional, {kTexture, 0U, 7U, 1U, 0U, 0U}}),
            Json::array({Edge(kTexture, "Texture", false)}));
        constexpr std::string_view kBroken = "0a000000000000000000000000000000";
        add(kBroken, "Material", "material-recipe", "Broken.recipe", "not a recipe",
            Json::array({Edge(kTexture, "Texture", false)}));
        std::ranges::sort(members,
                          [](const auto& left, const auto& right) { return left.at("name") < right.at("name"); });
        Files.AddCatalog("Project", "catalog.json", products, members);
        auto view = Files.Open();
        ASSERT_TRUE(view) << view.error().Field;
        auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
        ASSERT_TRUE(source);
        auto assets = app::OpenHostAssets(Host, *source, {.Resident = 1024ULL * 1024U, .Soft = {}});
        ASSERT_TRUE(assets);
        Assets = std::move(*assets);
        auto access = renderer::AcquireRenderer(Host);
        ASSERT_TRUE(access);
        auto session = access->TryBorrow();
        ASSERT_TRUE(session);
        Session = std::move(*session);
        ASSERT_TRUE(Session->Open({}));
        ASSERT_NO_FATAL_FAILURE(Create(First));
    }

    void Create(View& view) { renderer::test::CreateView(Host, Report, *Session, view); }

    void Close(View& view)
    {
        if (view.Scope.IsValid())
        {
            view.World.Release();
            view.Bridge.Release();
            EXPECT_TRUE(Host.BeginCloseScope(view.Scope, Report));
            EXPECT_TRUE(Host.TryFinishCloseScope(view.Scope, Report));
            view.Scope = {};
        }
    }

    void TearDown() override
    {
        Close(First);
        Close(Second);
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
            Session.Release();
        }
        Assets.reset();
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }

    [[nodiscard]] const auto& Backend() const { return RendererSessionTestAccess::ObserveFakeBackend(*Session); }
    [[nodiscard]] const auto& Records(const View& view) const
    {
        return *RendererSessionTestAccess::Scenes(*Session).Find(view.Scene);
    }
    [[nodiscard]] std::uint64_t Leases(unsigned id) const
    {
        for (const auto& holder : Assets->Manager().Inspect().Holders)
        {
            if (holder.Id == Id(id))
            {
                return holder.External;
            }
        }
        return 0;
    }

    [[nodiscard]] Status Sync(View& view)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;)
        {
            auto result = view.Bridge->SyncWithDiagnostics(*view.World, *Session, Failure);
            if (result || result.error() != renderer::MakeRendererError(renderer::RendererStage::kScene,
                                                                        renderer::RendererError::kBusy))
            {
                return result;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                ADD_FAILURE() << "场景同步超时";
                return result;
            }
            std::this_thread::yield();
        }
    }
};

TEST_F(RenderBinding, SceneProductValidation)
{
    auto& graph = First.World->Scenes();
    const scene::ObjectKey key{.Placements = {}, .Node = {.Low = 1}};
    const auto load = [&](const scene::SceneRenderable& value)
    {
        scene::LoadScene command;
        command.Recipe.Asset = {.Low = 1};
        auto& node = command.Recipe.Nodes.emplace_back();
        node.Key = key;
        node.SourceAsset = command.Recipe.Asset;
        node.Components.push_back({
            .Id = scene::kSceneRenderableComponent,
            .Fields =
                {
                    {.Id = scene::kSceneMeshField, .Type = scene::kSceneResourceKeyType, .Data = value.Mesh},
                    {.Id = scene::kSceneMaterialField, .Type = scene::kSceneResourceKeyType, .Data = value.Material},
                },
        });
        return graph.CommitAtSafePoint(std::move(command));
    };
    auto mixed = Panel();
    mixed.Mesh.Value = "legacy";
    auto wrong = Panel();
    wrong.Material.Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"};
    auto empty = Panel();
    empty.Mesh.Product.emplace().Kind = "Mesh";
    auto split = Panel();
    split.Material = {.Value = "legacy"};
    for (const auto& value : {mixed, wrong, empty, split})
    {
        const auto rejected = load(value);
        ASSERT_TRUE(rejected);
        EXPECT_EQ(rejected->Kind, scene::OutcomeKind::kFailed);
    }
    auto valid = Panel();
    valid.Mesh.Product = scene::ResourceProduct{
        .Asset = Id(4).Asset.Bytes,
        .SubId = 3U,
        .Kind = "Mesh",
        .Load = scene::ResourceLoad::kHard,
        .Location = scene::ResourceLocation::kExternal,
    };
    const auto result = load(valid);
    ASSERT_TRUE(result);
    if (!result->Instance)
    {
        FAIL() << "缺少发布的实例";
    }
    const auto actor = graph.Find(*result->Instance, key).and_then([&](const auto ref) { return graph.Resolve(ref); });
    ASSERT_TRUE(actor);
    const auto& published = actor->get<scene::SceneRenderable>();
    EXPECT_EQ(published.Mesh, valid.Mesh);
    EXPECT_EQ(published.Material, valid.Material);
    EXPECT_EQ(Assets->Manager().Inspect().PhysicalReads, 0U);
}

TEST_F(RenderBinding, SwitchDuringLoadAndUploadFailure)
{
    const auto panel = First.World->Native().entity().set(Panel(7));
    const auto busy = First.Bridge->Sync(*First.World, *Session);
    ASSERT_FALSE(busy);
    EXPECT_EQ(busy.error(),
              renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kBusy));
    panel.set(Panel());
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(7), 0U);
    EXPECT_EQ(Leases(5), 1U);
    ASSERT_EQ(Backend().MemoryTextureUploads.size(), 1U);
    const auto wall = Backend().MemoryTextureUploads.front();
    panel.set(Panel(7));
    RendererSessionTestAccess::FakeBackend(*Session).FailNext(renderer::RendererStage::kScene,
                                                              renderer::RendererError::kAssetUploadFailed,
                                                              {.Source = NativeErrorSourceId{81}, .Value = -1});
    const auto failed = Sync(First);
    ASSERT_FALSE(failed);
    EXPECT_EQ(renderer::GetRendererCause(failed.error()), renderer::RendererError::kAssetUploadFailed);
    EXPECT_EQ(Leases(7), 0U);
    EXPECT_EQ(Leases(5), 1U);
    EXPECT_EQ(Leases(4), 1U);
    EXPECT_NE(Records(First).Textures.Find(wall.Key), nullptr);
    EXPECT_FALSE(Records(First).SyncComplete);
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(7), 1U);
    EXPECT_EQ(Leases(5), 0U);
    EXPECT_EQ(Records(First).Textures.Find(wall.Key), nullptr);
    EXPECT_EQ(Backend().MemoryMeshUploads.size(), 1U);
    EXPECT_EQ(Backend().MemoryTextureUploads.size(), 2U);
}

TEST_F(RenderBinding, ExpiredHostAssembly)
{
    const auto source = Assets->Source();
    Assets.reset();
    auto next = app::OpenHostAssets(Host, source, {.Resident = 1024ULL * 1024U, .Soft = {}});
    ASSERT_TRUE(next);
    Assets = std::move(*next);
    First.World->Native().entity().set(Panel());
    const auto stale = First.Bridge->Sync(*First.World, *Session);
    ASSERT_FALSE(stale);
    EXPECT_EQ(stale.error(),
              renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kInvalidState));
    EXPECT_EQ(Assets->Manager().Inspect().PhysicalReads, 0U);
    Close(First);
    ASSERT_NO_FATAL_FAILURE(Create(Second));
    Second.World->Native().entity().set(Panel());
    ASSERT_TRUE(Sync(Second));
}

TEST_F(RenderBinding, FirstVisible)
{
    const auto& native = First.World->Native();
    const auto first = native.entity().set(Panel());
    const auto second = native.entity().set(Panel());
    EXPECT_EQ(Assets->Manager().Inspect().PhysicalReads, 0U);
    const auto waiting = First.Bridge->Sync(*First.World, *Session);
    ASSERT_FALSE(waiting);
    EXPECT_EQ(waiting.error(),
              renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kBusy));
    EXPECT_FALSE(Records(First).SyncComplete);
    ASSERT_TRUE(Sync(First));
    ASSERT_TRUE(Records(First).SyncComplete);
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Wall.recipe"], 1U);
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Wall.tex"], 1U);
    const auto stats = Assets->Manager().Inspect();
    EXPECT_EQ(stats.PhysicalReads, 3U);
    EXPECT_EQ(stats.HashChecks, 3U);
    EXPECT_EQ(stats.Decodes, 3U);
    EXPECT_EQ(stats.Requests, 0U);
    EXPECT_EQ(Leases(4), 2U);
    EXPECT_EQ(Leases(5), 2U);
    EXPECT_EQ(Leases(6), 0U);
    EXPECT_EQ(Backend().MemoryTextureUploads.size(), 1U);
    EXPECT_EQ(Backend().MemoryMeshUploads.size(), 1U);
    std::vector<renderer::InstanceDesc> instances;
    Records(First).Instances.Visit([&](auto, const auto& value) { instances.push_back(value); });
    ASSERT_EQ(instances.size(), 2U);
    EXPECT_EQ(instances.front().Material, instances.back().Material);
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_EQ(Assets->Manager().Inspect().Decodes, 3U);
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Panel.bin"], 2U);
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Wall.tex"], 2U);
    ASSERT_EQ(Backend().MemoryTextureUploads.size(), 2U);
    EXPECT_EQ(Backend().MemoryTextureUploads.front(), Backend().MemoryTextureUploads.back());
    first.destruct();
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(5), 1U);
    second.destruct();
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(5), 0U);
    EXPECT_EQ(Assets->Manager().Inspect().External, 0U);
    EXPECT_TRUE(Records(First).Materials.Find(instances.front().Material.Key) == nullptr);
}

TEST_F(RenderBinding, SoftBaseColor)
{
    auto& manager = Assets->Manager();
    ASSERT_TRUE(AssetRef<app::MeshAsset>(Id(4)).LoadSynchronous(manager));
    ASSERT_TRUE(AssetRef<app::MaterialAsset>(Id(9)).LoadSynchronous(manager));
    const auto before = manager.Inspect();
    EXPECT_FALSE(Files.Pack->Reads.contains("CompiledAssets/Wall.tex"));
    First.World->Native().entity().set(Panel(9));
    First.World->Native().entity().set(Panel(9));
    ASSERT_TRUE(Sync(First));
    const auto after = manager.Inspect();
    const auto wallPhysicalReads = after.PhysicalReads - before.PhysicalReads;
    const auto wallLogicalChecks = after.HashChecks - before.HashChecks;
    const auto wallInstanceLeases = Leases(6);
    const auto wallUploadsInScene = Backend().MemoryTextureUploads.size();
    EXPECT_EQ(wallPhysicalReads, 1U);
    EXPECT_EQ(wallLogicalChecks, 1U);
    EXPECT_EQ(wallInstanceLeases, 2U);
    EXPECT_EQ(wallUploadsInScene, 1U);
}

TEST_F(RenderBinding, SecondPanelFails)
{
    Files.Pack->Files.erase("CompiledAssets/Tile.tex");
    First.World->Native().entity().set(Panel());
    ASSERT_TRUE(Sync(First));
    const auto second = First.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Sync(First));
    EXPECT_FALSE(Records(First).SyncComplete);
    EXPECT_TRUE(Failure);
    const auto firstPanelLeasesAfterFailure = Leases(5);
    EXPECT_EQ(firstPanelLeasesAfterFailure, 1U);
    EXPECT_EQ(Leases(4), 1U);
    EXPECT_EQ(Assets->Manager().Inspect().Requests, 0U);
    EXPECT_FALSE(Sync(First));
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Tile.tex"], 1U);
    second.set(Panel());
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(5), 2U);
    second.set(Panel(7));
    EXPECT_FALSE(Sync(First));
    EXPECT_EQ(Leases(5), 2U);
    EXPECT_EQ(Backend().MemoryTextureUploads.size(), 1U);
}

TEST_F(RenderBinding, SeparateWorlds)
{
    ASSERT_NO_FATAL_FAILURE(Create(Second));
    First.World->Native().entity().set(Panel());
    Second.World->Native().entity().set(Panel());
    EXPECT_FALSE(First.Bridge->Sync(*First.World, *Session));
    EXPECT_FALSE(Second.Bridge->Sync(*Second.World, *Session));
    Close(First);
    ASSERT_TRUE(Sync(Second));
    EXPECT_EQ(Leases(5), 1U);
    EXPECT_TRUE(Records(Second).SyncComplete);
    ASSERT_NO_FATAL_FAILURE(Create(First));
    First.World->Native().entity().set(Panel());
    ASSERT_TRUE(Sync(First));
    ASSERT_EQ(Backend().MemoryTextureUploads.size(), 2U);
    EXPECT_NE(Backend().MemoryTextureUploads.front(), Backend().MemoryTextureUploads.back());
    EXPECT_EQ(Leases(5), 2U);
    Close(Second);
    EXPECT_EQ(Leases(5), 1U);
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Wall.tex"], 1U);
}

TEST_F(RenderBinding, ExplicitRetry)
{
    ASSERT_NO_FATAL_FAILURE(Create(Second));
    auto tile = Files.Pack->Files.extract("CompiledAssets/Tile.tex");
    First.World->Native().entity().set(Panel(7));
    Second.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    const auto original = *Failure->Report;
    EXPECT_EQ(Failure->Kind, app::SceneResourceKind::kTexture);
    EXPECT_EQ(Failure->Cause, original.Failure);
    EXPECT_EQ(original.Requested.Id, Id(7));
    EXPECT_EQ(original.Requested.Kind, "Material");
    EXPECT_FALSE(original.Requested.Origin.empty());
    ASSERT_EQ(original.Chain.size(), 1U);
    EXPECT_EQ(original.Chain.front().Parent, Id(7));
    ASSERT_EQ(original.Chain.front().Fields.size(), 1U);
    EXPECT_EQ(original.Chain.front().Fields.front().Id, Id(8));
    EXPECT_EQ(original.Id, Id(8));
    EXPECT_EQ(original.Domain, Host.HostScope().Domain);
    EXPECT_NE(original.Generation, 0U);
    EXPECT_NE(original.Batch, 0U);
    EXPECT_NE(original.Attempt, 0U);
    EXPECT_EQ(original.Revision, 0U);
    EXPECT_EQ(original.Stage, LoadStage::kRead);
    EXPECT_EQ(original.Member, "Tile.tex");
    EXPECT_EQ(original.ExpectedKind, "Texture");
    EXPECT_EQ(original.ActualKind, original.ExpectedKind);
    ASSERT_FALSE(Sync(Second));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    EXPECT_EQ(Failure->Report->Attempt, original.Attempt);
    const auto readsAtFailure = Files.Pack->Reads.at("CompiledAssets/Tile.tex");
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        EXPECT_FALSE(Sync(First));
        EXPECT_FALSE(Sync(Second));
        EXPECT_EQ(Assets->Manager().Inspect().Requests, 0U);
    }
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), readsAtFailure);
    auto wrongSource = original;
    ++wrongSource.Batch;
    EXPECT_FALSE(Assets->RetryVisibleAsset(wrongSource));
    ASSERT_TRUE(Assets->RetryVisibleAsset(original));
    EXPECT_FALSE(Assets->RetryVisibleAsset(original));
    ASSERT_FALSE(Sync(First));
    ASSERT_FALSE(Sync(Second));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    const auto latest = *Failure->Report;
    EXPECT_GT(latest.Attempt, original.Attempt);
    EXPECT_FALSE(First.Bridge->RetryAsset(original));
    EXPECT_FALSE(Assets->RetryVisibleAsset(original));
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), readsAtFailure + 1U);

    Files.Pack->Files.insert(std::move(tile));
    ASSERT_TRUE(Assets->RetryVisibleAsset(latest));
    Close(Second);
    ASSERT_TRUE(Sync(First));
    EXPECT_FALSE(Failure);
    EXPECT_TRUE(Records(First).SyncComplete);
    EXPECT_EQ(Leases(7), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), readsAtFailure + 2U);
    EXPECT_FALSE(Assets->RetryVisibleAsset(latest));
}

TEST_F(RenderBinding, QueuedWorldJoinsRetry)
{
    ASSERT_NO_FATAL_FAILURE(Create(Second));
    auto tile = Files.Pack->Files.extract("CompiledAssets/Tile.tex");
    First.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少纹理读取故障";
    }
    const auto failed = *Failure->Report;
    const auto reads = Files.Pack->Reads.at("CompiledAssets/Tile.tex");
    Second.World->Native().entity().set(Panel(7));
    // 只提交一次，保留未被 Pump 接纳的普通请求。
    const auto queued = Second.Bridge->Sync(*Second.World, *Session);
    ASSERT_FALSE(queued);
    ASSERT_EQ(queued.error(),
              renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kBusy));
    Files.Pack->Files.insert(std::move(tile));
    ASSERT_TRUE(Assets->RetryVisibleAsset(failed));
    ASSERT_TRUE(Sync(First));
    ASSERT_TRUE(Sync(Second));
    EXPECT_TRUE(Records(First).SyncComplete);
    EXPECT_TRUE(Records(Second).SyncComplete);
    EXPECT_EQ(Leases(7), 2U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), reads + 1U);
}

TEST_F(RenderBinding, QueuedWorldSurvivesRetryOwnerExit)
{
    ASSERT_NO_FATAL_FAILURE(Create(Second));
    auto tile = Files.Pack->Files.extract("CompiledAssets/Tile.tex");
    First.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少纹理读取故障";
    }
    const auto failed = *Failure->Report;
    Second.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Second.Bridge->Sync(*Second.World, *Session));
    Files.Pack->Files.insert(std::move(tile));
    ASSERT_TRUE(First.Bridge->RetryAsset(failed));
    Close(First);
    ASSERT_TRUE(Sync(Second));
    EXPECT_EQ(Leases(7), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), 2U);
}

TEST_F(RenderBinding, ResumeAfterBudgetRelease)
{
    Close(First);
    const auto source = Assets->Source();
    Assets.reset();
    constexpr std::uint64_t kLimit = 4096;
    auto reopened = app::OpenHostAssets(Host, source, {.Resident = kLimit, .Soft = {}});
    ASSERT_TRUE(reopened);
    Assets = std::move(*reopened);
    ASSERT_NO_FATAL_FAILURE(Create(First));
    const auto panel = First.World->Native().entity().set(Panel());
    ASSERT_TRUE(Sync(First));
    auto& manager = Assets->Manager();
    std::vector<BlockLease> blocks;
    const auto blockSize = Files.Pack->Files.at("CompiledAssets/Wall.tex").size();
    const auto count = (kLimit - manager.Inspect().ResidentBytes) / blockSize;
    ASSERT_GT(count, 0U);
    for (std::uint64_t i = 0; i < count; ++i)
    {
        auto block = manager.ReopenBlock(Id(6));
        ASSERT_TRUE(block);
        blocks.push_back(std::move(*block));
    }
    panel.set(Panel(7));
    const auto denied = Sync(First);
    ASSERT_FALSE(denied);
    ASSERT_EQ(denied.error(), MakeAssetError(AssetError::kLimitExceeded));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少预算诊断";
    }
    const auto failure = *Failure->Report;
    EXPECT_EQ(failure.Stage, LoadStage::kBudget);
    EXPECT_FALSE(Assets->RetryVisibleAsset(failure));
    const auto before = manager.Inspect();
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        if (frame == 30)
        {
            // 已归还一块，但可用额度仍不足以装配目标材质。
            blocks.pop_back();
        }
        // 其他已驻留项的命中与释放不能触发重新提交。
        ASSERT_TRUE(AssetRef<app::MeshAsset>(Id(4)).LoadSynchronous(manager));
        const auto paused = First.Bridge->Sync(*First.World, *Session);
        ASSERT_FALSE(paused);
        EXPECT_EQ(paused.error(), denied.error());
    }
    EXPECT_EQ(manager.Inspect().AdmissionAttempts, before.AdmissionAttempts);
    EXPECT_EQ(manager.Inspect().PhysicalReads, before.PhysicalReads);
    EXPECT_EQ(Leases(5), 1U);
    blocks.clear();
    ASSERT_TRUE(Sync(First));
    EXPECT_TRUE(Records(First).SyncComplete);
    EXPECT_EQ(Leases(7), 1U);
    EXPECT_EQ(Leases(5), 0U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), 1U);
}

TEST_F(RenderBinding, HardGroupWaitsForExternalBudget)
{
    Close(First);
    const auto source = Assets->Source();
    Assets.reset();
    constexpr std::uint64_t kLimit = 4096;
    auto reopened = app::OpenHostAssets(Host, source, {.Resident = kLimit, .Soft = {}});
    ASSERT_TRUE(reopened);
    Assets = std::move(*reopened);
    ASSERT_NO_FATAL_FAILURE(Create(First));
    const auto panel = First.World->Native().entity().set(Panel());
    ASSERT_TRUE(Sync(First));
    auto& manager = Assets->Manager();
    // 留给 Tile 的空间足够单独装配材质或纹理，但不能同时预留两者。
    constexpr std::uint64_t kHeadroom = 620;
    std::vector<BlockLease> blocks;
    const auto blockSize = Files.Pack->Files.at("CompiledAssets/Wall.tex").size();
    const auto count = (kLimit - manager.Inspect().ResidentBytes - kHeadroom) / blockSize;
    ASSERT_GT(count, 0U);
    for (std::uint64_t i = 0; i < count; ++i)
    {
        auto block = manager.ReopenBlock(Id(6));
        ASSERT_TRUE(block);
        blocks.push_back(std::move(*block));
    }
    const auto pressure = manager.Inspect();
    panel.set(Panel(7));
    ASSERT_FALSE(First.Bridge->Sync(*First.World, *Session));
    ASSERT_FALSE(First.Bridge->Sync(*First.World, *Session));
    // 先排空本次已取消的材质读取，再观察后续帧。
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (manager.Inspect().ReservedBytes != pressure.ReservedBytes)
    {
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        ASSERT_TRUE(manager.Pump(16));
        std::this_thread::yield();
    }
    const auto before = manager.Inspect();
    EXPECT_GT(before.CpuReservations, pressure.CpuReservations);
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        ASSERT_FALSE(First.Bridge->SyncWithDiagnostics(*First.World, *Session, Failure));
    }
    const auto after = manager.Inspect();
    EXPECT_EQ(after.AdmissionAttempts, before.AdmissionAttempts);
    EXPECT_EQ(after.CpuReservations, before.CpuReservations);
    EXPECT_EQ(after.PhysicalReads, before.PhysicalReads);
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少纹理预算拒绝报告";
    }
    EXPECT_EQ(Failure->Report->Id, Id(8));
    EXPECT_EQ(Failure->Report->Failure, MakeAssetError(AssetError::kLimitExceeded));
    EXPECT_EQ(Leases(5), 1U);
    blocks.clear();
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(7), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), 1U);
}

TEST_F(RenderBinding, RetrySharedHardAndSoft)
{
    ASSERT_NO_FATAL_FAILURE(Create(Second));
    auto wall = Files.Pack->Files.extract("CompiledAssets/Wall.tex");
    First.World->Native().entity().set(Panel());
    Second.World->Native().entity().set(Panel(9));
    Second.World->Native().entity().set(Panel(9));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少硬依赖故障";
    }
    const auto hard = *Failure->Report;
    ASSERT_FALSE(Sync(Second));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少软依赖故障";
    }
    EXPECT_EQ(Failure->Report->Attempt, hard.Attempt);
    EXPECT_EQ(Failure->Report->Requested.Id, Id(6));
    EXPECT_EQ(hard.Requested.Id, Id(5));
    ASSERT_TRUE(First.Bridge->RetryAsset(hard));
    // 由 First 单独推进。Second 仍未领取上次失败，也必须加入下一次恢复。
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少再次读取的故障";
    }
    const auto latest = *Failure->Report;
    EXPECT_GT(latest.Attempt, hard.Attempt);
    Files.Pack->Files.insert(std::move(wall));
    ASSERT_TRUE(Assets->RetryVisibleAsset(latest));
    ASSERT_TRUE(Sync(First));
    ASSERT_TRUE(Sync(Second));
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Wall.tex"), 3U);
    EXPECT_EQ(Leases(6), 2U);
    EXPECT_EQ(Leases(5), 1U);
    EXPECT_EQ(Leases(9), 2U);
}

TEST_F(RenderBinding, RebindWhileFailed)
{
    Files.Pack->Files.erase("CompiledAssets/Tile.tex");
    const auto panel = First.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    const auto stale = *Failure->Report;
    panel.set(Panel());
    EXPECT_FALSE(Assets->RetryVisibleAsset(stale));
    ASSERT_TRUE(Sync(First));
    EXPECT_FALSE(Failure);
    EXPECT_FALSE(Assets->RetryVisibleAsset(stale));
    EXPECT_FALSE(First.Bridge->RetryAsset(stale));
    EXPECT_EQ(Leases(5), 1U);
    EXPECT_EQ(Leases(7), 0U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), 1U);
    panel.set(Panel(7));
    ASSERT_FALSE(Sync(First));
    Close(First);
    EXPECT_FALSE(Assets->RetryVisibleAsset(stale));
}

TEST_F(RenderBinding, SameDomainOldManager)
{
    auto wall = Files.Pack->Files.extract("CompiledAssets/Wall.tex");
    First.World->Native().entity().set(Panel(9));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    const auto previous = *Failure->Report;
    Close(First);
    const auto source = Assets->Source();
    Assets.reset();
    auto reopened = app::OpenHostAssets(Host, source, {.Resident = 1024ULL * 1024U, .Soft = {}});
    ASSERT_TRUE(reopened);
    Assets = std::move(*reopened);
    ASSERT_NO_FATAL_FAILURE(Create(First));
    First.World->Native().entity().set(Panel(9));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    const auto current = *Failure->Report;
    EXPECT_EQ(current.Domain, previous.Domain);
    EXPECT_EQ(current.Attempt, previous.Attempt);
    EXPECT_EQ(current.Batch, previous.Batch);
    EXPECT_EQ(current.Generation, previous.Generation);
    EXPECT_EQ(current.Requested.Id, Id(6));
    Files.Pack->Files.insert(std::move(wall));
    EXPECT_FALSE(Assets->RetryVisibleAsset(previous));
    EXPECT_FALSE(First.Bridge->RetryAsset(previous));
    ASSERT_TRUE(First.Bridge->RetryAsset(current));
    ASSERT_TRUE(Sync(First));
    EXPECT_EQ(Leases(6), 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Wall.tex"), 3U);
}

TEST_F(RenderBinding, DecodeDoesNotSpin)
{
    First.World->Native().entity().set(Panel(10));
    ASSERT_FALSE(Sync(First));
    if (!Failure || !Failure->Report)
    {
        FAIL() << "缺少实际失败成员报告";
    }
    const auto failed = *Failure->Report;
    EXPECT_EQ(Failure->Kind, app::SceneResourceKind::kMaterial);
    EXPECT_EQ(failed.Stage, LoadStage::kDecode);
    EXPECT_EQ(failed.Id, Id(10));
    const auto before = Assets->Manager().Inspect();
    EXPECT_FALSE(Assets->RetryVisibleAsset(failed));
    EXPECT_FALSE(First.Bridge->RetryAsset(failed));
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        EXPECT_FALSE(Sync(First));
    }
    const auto after = Assets->Manager().Inspect();
    EXPECT_EQ(after.PhysicalReads - before.PhysicalReads, 0U);
    EXPECT_EQ(after.Decodes, before.Decodes);
    EXPECT_EQ(after.Requests, 0U);
    EXPECT_EQ(after.External, 0U);
}

TEST_F(RenderBinding, DocumentPausesAfterStartup)
{
    Files.Pack->Files.erase("CompiledAssets/Tile.tex");
    const auto panel = First.World->Native().entity().set(Panel(7));
    ASSERT_FALSE(Sync(First));
    app::detail::GraphicsApplication graphics(*Session, {});
    auto& backend = RendererSessionTestAccess::FakeBackend(*Session);
    backend.Controls().Submissions = {{.DeviceGeneration = Session->OverlayDeviceGeneration(), .Queue = 0, .Value = 1}};
    app::GameEntry entry(std::make_unique<renderer::test::DocumentGame>(First));
    const app::detail::Drawable drawable{
        .Surface = renderer::NativeSurface{renderer::WaylandSurface{}},
        .Size = {.Width = 64, .Height = 64},
    };
    const auto startup = graphics.Frame(entry, drawable);
    ASSERT_FALSE(startup);
    EXPECT_EQ(startup.error(), MakeAssetError(AssetError::kReadFailed));
    panel.set(Panel());
    ASSERT_TRUE(Sync(First));
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    backend.Work().Complete(backend.Controls().Submissions.front());
    ASSERT_EQ(Backend().SuccessfulSubmissions, 1U);
    panel.set(Panel(7));
    ASSERT_FALSE(Sync(First));
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        ASSERT_TRUE(graphics.Frame(entry, drawable));
    }
    EXPECT_EQ(Backend().SuccessfulSubmissions, 1U);
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Tile.tex"), 1U);
    panel.set(Panel());
    ++backend.Controls().Submissions.front().Value;
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    backend.Work().Complete(backend.Controls().Submissions.front());
    EXPECT_EQ(Backend().SuccessfulSubmissions, 2U);
}

TEST_F(RenderBinding, CorruptMaterial)
{
    Files.Pack->Files.at("CompiledAssets/Wall.recipe").back() ^= std::byte{1};
    First.World->Native().entity().set(Panel());
    EXPECT_FALSE(Sync(First));
    if (!Failure)
    {
        FAIL() << "缺少损坏材质诊断";
    }
    EXPECT_EQ(Failure->Key, "Wall.recipe");
    EXPECT_EQ(Files.Pack->Reads["CompiledAssets/Wall.recipe"], 1U);
    EXPECT_TRUE(Backend().MemoryMeshUploads.empty());
    EXPECT_EQ(Assets->Manager().Inspect().External, 0U);
}
} // namespace
} // namespace pg::asset::test
