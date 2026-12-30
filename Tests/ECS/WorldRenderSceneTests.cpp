#include "FakeFrameBackend.h"
#include "GraphicsApplication.h"
#include "RenderSceneStore.h"
#include "RendererDeclaration.h"

#include <DocumentSceneFrame.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <LogTypes.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <NativeSurface.h>
#include <RegistrationContext.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>
#include <array>
#include <cstddef>
#include <expected>
#include <flecs.h>
#include <format>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::app::test
{
namespace
{
using renderer::RendererError;
using renderer::RendererSession;
using renderer::detail::FakeFrameBackend;
using renderer::detail::RendererSessionTestAccess;

constexpr module::ModuleId kBridgeOwner{.Bytes = {std::byte{0xf7}, std::byte{0x27}}};
constexpr module::DeclarationId kBridgeDeclaration{.Bytes = {std::byte{0xf7}, std::byte{0x28}}};

const module::ModuleDefinition* QueryTestBridge() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor = {.Id = kBridgeOwner,
                       .Version = {.Major = 1},
                       .Dependencies = kDependencies,
                       .DisplayName = "Bridge",
                       .BuildIdentity = {}},
        .RegisterModule = [](module::RegistrationContext& registration) noexcept
        { return WorldRenderScene::Declare(registration, kBridgeDeclaration); },
    };
    return &kDefinition;
}

const module::ModuleDefinition* QueryTestRenderer() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor = {.Id = renderer::kRendererModuleId,
                       .Version = {.Major = 1},
                       .Dependencies = {},
                       .DisplayName = "Fake renderer",
                       .BuildIdentity = {}},
        .RegisterModule =
            [](module::RegistrationContext& registration) noexcept
        {
            return registration.DeclareFactory(
                renderer::detail::kRendererSessionDeclaration, service::Scope::kHost,
                module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                                     {
                                         auto backend = std::make_unique<FakeFrameBackend>();
                                         backend->Controls().MeshLayout = {
                                             .IndexCount = 3,
                                             .VertexCount = 3,
                                             .Ranges = {{.IndexCount = 3}},
                                         };
                                         // RendererSession 不可移动，须在分配时直接构造。
                                         // NOLINTNEXTLINE(modernize-make-unique)
                                         auto session = std::unique_ptr<RendererSession>{
                                             new RendererSession(RendererSessionTestAccess::Make(std::move(backend)))};
                                         const auto owned = context.Own(std::move(session));
                                         return owned ? Status{} : std::unexpected(owned.error());
                                     }});
        },
    };
    return &kDefinition;
}

struct SceneInstance
{
    renderer::detail::RenderSlot Key;
    renderer::InstanceDesc Value;
};

renderer::RendererOpenDesc SceneAssets()
{
    renderer::RendererOpenDesc open;
    open.AssetFiles = {
        {"wall.bin", "Meshes/wall.bin"},
        {"wall.tex", "Textures/wall.tex"},
        {"Meshes/panel.gltf", "Meshes/panel.bin"},
        {"Meshes/alternate.gltf", "Meshes/alternate.bin"},
        {"Textures/panel.png", "Textures/panel.tex"},
    };
    return open;
}

[[nodiscard]] detail::Drawable FakeDrawable() noexcept
{
    return {
        .Surface = renderer::NativeSurface{renderer::WaylandSurface{}},
        .Size = {.Width = 64, .Height = 64},
    };
}

// 测试通过真实 GraphicsApplication::Frame 调用 Game 使用的 Application 帧逻辑。
class SceneFrameGame final
{
public:
    SceneFrameGame(app::WorldRenderScene& bridge, ecs::World& world, renderer::SceneId scene) noexcept
        : Bridge(&bridge)
        , World(&world)
        , Scene(scene)
    {
    }
    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    [[nodiscard]] Result<LoopControl> Frame(GraphicsContext& graphics) noexcept
    {
        return Document.Draw(graphics, *Bridge, *World, Scene, RequestReopen)
            .transform(
                [&](const auto& result)
                {
                    LastDraw = result;
                    return LoopControl::kContinue;
                });
    }
    void Stop() noexcept {}
    void SetReopen(bool value) noexcept { RequestReopen = value; }
    [[nodiscard]] auto Last() const noexcept { return LastDraw; }

private:
    app::WorldRenderScene* Bridge;
    ecs::World* World;
    renderer::SceneId Scene;
    DocumentSceneFrame Document;
    DocumentFrameResult LastDraw{.Frame = FrameResult::kSkipped};
    bool RequestReopen{};
};

class WorldRenderScene : public testing::Test
{
protected:
    void SetUp() override
    {
        const std::array queries{ecs::QueryEcsModule, QueryTestRenderer, QueryTestBridge};
        const engine::HostStartupConfig config{
            .AdditionalResidentQueries = queries,
            .ResidentBindings = {},
            .Modules = {},
            .ModuleBindings = {},
            .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
        };
        ASSERT_TRUE(Host.Start(config, Report));
        const auto context = Host.CreateContext(Report);
        ASSERT_TRUE(context);
        const auto scope = Host.CreateWorld(*context, Report);
        ASSERT_TRUE(scope);
        Scope = *scope;
        const auto world = ecs::AcquireWorld(Host, Scope);
        ASSERT_TRUE(world);
        World = *world;
        {
            const auto borrowed = World.TryBorrow();
            ASSERT_TRUE(borrowed);
            (*borrowed)->Native().component<WorldMeshInstance>();
        }
        const auto bridge = app::WorldRenderScene::Acquire(Host, Scope, kBridgeOwner, kBridgeDeclaration);
        ASSERT_TRUE(bridge);
        Bridge = *bridge;
        const auto rendererAccess = renderer::AcquireRenderer(Host);
        ASSERT_TRUE(rendererAccess);
        auto rendererBorrow = rendererAccess->TryBorrow();
        ASSERT_TRUE(rendererBorrow);
        Session = std::move(*rendererBorrow);
        ASSERT_TRUE(Session->Open(SceneAssets()));
        ASSERT_TRUE(Session->Attach(renderer::SurfaceId{1}, renderer::NativeSurface{renderer::WaylandSurface{}},
                                    {.Width = 64, .Height = 64}));
        const auto scene = Session->CreateScene();
        ASSERT_TRUE(scene);
        Scene = *scene;
        auto& store = RendererSessionTestAccess::Scenes(*Session);
        const auto mesh = store.RegisterMesh(Scene, "wall.bin");
        ASSERT_TRUE(mesh);
        ASSERT_TRUE(store.SetMeshLayout(*mesh, {.IndexCount = 3, .VertexCount = 3, .Ranges = {{.IndexCount = 3}}}));
        const auto texture = store.RegisterTexture(Scene, "wall.tex");
        ASSERT_TRUE(texture);
        const auto material = Session->CreateMaterial(Scene, *texture);
        ASSERT_TRUE(material);
        Desc = {.Mesh = *mesh, .Material = *material, .World = {}};
        const auto borrow = Bridge.TryBorrow();
        ASSERT_TRUE(borrow);
        ASSERT_TRUE((*borrow)->Bind(Host, Scene));
    }

    void TearDown() override
    {
        if (Scope.IsValid())
        {
            EXPECT_TRUE(RetireWorld());
        }
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
            Session.Release();
        }
        if (Host.GetState() == engine::HostState::kReady)
        {
            EXPECT_TRUE(Host.BeginShutdown(Report));
            EXPECT_TRUE(Host.TryFinishShutdown(Report));
        }
    }

    Status RetireWorld()
    {
        if (const auto begun = Host.BeginCloseScope(Scope, Report); !begun)
        {
            return begun;
        }
        const auto closed = Host.TryFinishCloseScope(Scope, Report);
        if (closed)
        {
            Scope = {};
        }
        return closed;
    }

    [[nodiscard]] std::vector<SceneInstance> Instances()
    {
        std::vector<SceneInstance> result;
        RendererSessionTestAccess::Scenes(*Session).Find(Scene)->Instances.Visit(
            [&](auto key, const auto& value) { result.push_back({.Key = key, .Value = value}); });
        return result;
    }

    // GoogleTest 各用例直接操作同一组宿主夹具。
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    module::ScopeHandle Scope;
    module::ScopeAccess<ecs::World> World;
    module::ScopeAccess<app::WorldRenderScene> Bridge;
    module::ScopeBorrow<RendererSession> Session;
    renderer::SceneId Scene;
    renderer::InstanceDesc Desc;
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)
};

TEST_F(WorldRenderScene, InitialSyncAndRetirementOutsideFrame)
{
    {
        const auto world = World.TryBorrow();
        const auto bridge = Bridge.TryBorrow();
        ASSERT_TRUE(world);
        ASSERT_TRUE(bridge);
        (*world)->Native().entity().set(WorldMeshInstance{Desc});
        ASSERT_TRUE((*bridge)->Sync(**world, *Session));
        ASSERT_EQ(Instances().size(), 1U);
        EXPECT_EQ(Instances().front().Value, Desc);
        const auto original = Instances().front().Key;
        ASSERT_TRUE((*bridge)->Sync(**world, *Session));
        EXPECT_EQ(Instances().front().Key, original);
    }
    EXPECT_FALSE(Session->Release(Scene, Desc.Material));
    ASSERT_TRUE(RetireWorld());
    EXPECT_FALSE(Bridge.TryBorrow());
    EXPECT_TRUE(Instances().empty());
    EXPECT_TRUE(Session->Release(Scene, Desc.Material));
}

TEST_F(WorldRenderScene, ManagedScene)
{
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    auto& graph = (*world)->Scenes();
    const auto& native = (*world)->Native();
    native.component<scene::SceneRenderable>();

    const scene::ObjectKey root{.Placements = {}, .Node = {.Low = 1}};
    const scene::ObjectKey child{.Placements = {}, .Node = {.Low = 2}};
    const scene::AssetId asset{.Low = 1};
    const scene::ComponentRecipe renderable{
        .Id = scene::kSceneRenderableComponent,
        .Fields =
            {
                {
                    .Id = scene::kSceneMeshField,
                    .Type = scene::kSceneResourceKeyType,
                    .Data = scene::ResourceKey{.Value = "Meshes/panel.gltf"},
                },
                {
                    .Id = scene::kSceneMaterialField,
                    .Type = scene::kSceneResourceKeyType,
                    .Data = scene::ResourceKey{.Value = "Textures/panel.png"},
                },
            },
    };
    const auto node = [&](const scene::ObjectKey& key, std::optional<scene::ObjectKey> parent, std::string matrix)
    {
        scene::FieldRecipe local{
            .Id = scene::kSceneLocalTransformField, .Type = scene::kSceneAffineType, .Data = std::move(matrix)};
        scene::ComponentRecipe spatial{
            .Id = scene::kSceneSpatialComponent,
            .Fields = {std::move(local)},
        };
        return scene::NodeRecipe{
            .Key = key,
            .SourceAsset = asset,
            .Name = {},
            .Parent = std::move(parent),
            .Components = {std::move(spatial), renderable},
        };
    };
    const auto loaded = graph.CommitAtSafePoint(scene::LoadScene{
        .Recipe =
            {
                .Placement = {},
                .Asset = asset,
                .Anchor = {},
                .Nodes =
                    {
                        node(root, {}, "[1,0,0,0,0,1,0,0,0,0,1,0,0.25,0,0,1]"),
                        node(child, root, "[1,0,0,0,0,1,0,0,0,0,1,0,0.5,0,0,1]"),
                    },
            },
        .Bindings = {},
        .Instances = {},
    });
    ASSERT_TRUE(loaded);
    ASSERT_TRUE(loaded->Instance);
    // ASSERT_TRUE 已确保实例存在。
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
    const auto instance = *loaded->Instance;
    const auto actor = graph.Find(instance, child).and_then([&](auto ref) { return graph.Resolve(ref); });
    ASSERT_TRUE(actor);
    actor->set(WorldMeshInstance{Desc});

    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    const auto initial = Instances();
    const auto firstVisibleCount = initial.size();
    ASSERT_EQ(firstVisibleCount, 2U);
    const auto& store = RendererSessionTestAccess::Scenes(*Session);
    std::size_t meshRegistrationsInScene{};
    store.Find(Scene)->Meshes.Visit(
        [&](auto, const renderer::detail::SceneMesh& mesh)
        {
            const auto* key = std::get_if<std::string>(&mesh.Source);
            meshRegistrationsInScene += key != nullptr && *key == "Meshes/panel.gltf" ? 1U : 0U;
        });
    EXPECT_EQ(meshRegistrationsInScene, 1U);
    EXPECT_NE(initial.front().Value.Mesh, Desc.Mesh);
    EXPECT_EQ(initial.front().Value.Mesh, initial.back().Value.Mesh);
    EXPECT_EQ(initial.front().Value.Material, initial.back().Value.Material);
    const auto* material = store.Find(Scene)->Materials.Find(initial.front().Value.Material.Key);
    ASSERT_NE(material, nullptr);
    const auto texture = material->Texture;
    EXPECT_EQ(initial.front().Value.World.Elements.at(12), 0.25F);
    EXPECT_EQ(initial.back().Value.World.Elements.at(12), 0.75F);
    auto otherView = renderer::RenderView{};
    otherView.WorldToClip.Elements.at(12) = 0.25F;
    EXPECT_TRUE(Session->PresentScene(Scene, {}, {}));
    EXPECT_TRUE(Session->PresentScene(Scene, otherView, {}));
    EXPECT_EQ(Instances().back().Key, initial.back().Key);

    auto bad = actor->get<scene::SceneRenderable>();
    bad.Material.Value = "Textures/missing.png";
    actor->set(std::move(bad));
    EXPECT_FALSE((*bridge)->Sync(**world, *Session));
    const auto gated = Session->PresentScene(Scene, otherView, {});
    ASSERT_FALSE(gated);
    EXPECT_EQ(renderer::GetRendererCause(gated.error()), RendererError::kSceneSyncIncomplete);
    actor->set(
        scene::SceneRenderable{.Mesh = {.Value = "Meshes/panel.gltf"}, .Material = {.Value = "Textures/panel.png"}});
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));

    ASSERT_TRUE(Session->Reopen(SceneAssets()));
    ASSERT_TRUE(Session->Attach(renderer::SurfaceId{2}, renderer::NativeSurface{renderer::WaylandSurface{}},
                                {.Width = 64, .Height = 64}));
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    EXPECT_EQ(Instances().front().Value, initial.front().Value);
    EXPECT_EQ(Instances().back().Key, initial.back().Key);
    EXPECT_TRUE(Session->PresentScene(Scene, {}, {}));

    const auto external = Session->AddInstance(Scene, initial.front().Value);
    ASSERT_TRUE(external);
    const auto unloaded = graph.CommitAtSafePoint(scene::Unload{.Instance = instance});
    ASSERT_TRUE(unloaded);
    ASSERT_EQ(unloaded->Kind, scene::OutcomeKind::kSucceeded);
    const auto busy = (*bridge)->Sync(**world, *Session);
    ASSERT_FALSE(busy);
    EXPECT_EQ(renderer::GetRendererCause(busy.error()), RendererError::kBusy);
    ASSERT_EQ(Instances().size(), 1U);
    const auto releases = RendererSessionTestAccess::ObserveFakeBackend(*Session).TextureReleases;
    ASSERT_TRUE(Session->RemoveInstance(Scene, *external));
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    EXPECT_TRUE(Instances().empty());
    EXPECT_FALSE(store.Find(Scene)->Meshes.Find(initial.front().Value.Mesh.Key));
    EXPECT_FALSE(store.Find(Scene)->Materials.Find(initial.front().Value.Material.Key));
    EXPECT_FALSE(store.Find(Scene)->Textures.Find(texture.Key));
    EXPECT_EQ(RendererSessionTestAccess::ObserveFakeBackend(*Session).TextureReleases, releases + 1U);
}

TEST_F(WorldRenderScene, DocumentFrameSkipsFailedSyncAndUsesLatestWorldNextFrame)
{
    ASSERT_TRUE(Session->Detach(renderer::SurfaceId{1}));
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    detail::GraphicsApplication graphics(*Session, SceneAssets());
    auto game = std::make_unique<SceneFrameGame>(**bridge, **world, Scene);
    const auto* observer = game.get();
    GameEntry entry(std::move(game));
    const auto drawable = FakeDrawable();
    const auto& native = (*world)->Native();
    native.component<scene::SceneRenderable>();
    native.component<scene::SceneSpatial>();
    const auto actor = native.entity();
    actor.set(
        scene::SceneRenderable{.Mesh = {.Value = "Meshes/absent.gltf"}, .Material = {.Value = "Textures/panel.png"}});
    const auto invalid = graphics.Frame(entry, drawable);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(renderer::GetRendererCause(invalid.error()), RendererError::kInvalidReference);

    actor.set(
        scene::SceneRenderable{.Mesh = {.Value = "Meshes/panel.gltf"}, .Material = {.Value = "Textures/panel.png"}});
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    ASSERT_EQ(observer->Last().Frame, FrameResult::kPresentRequested);
    constexpr std::array<float, 16> kIdentity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const auto& view = RendererSessionTestAccess::ObserveFakeBackend(*Session).LastSceneView;
    ASSERT_TRUE(view);
    EXPECT_EQ(view.value().WorldToClip.Elements, kIdentity);
    ASSERT_EQ(Instances().size(), 1U);
    const auto first = Instances().front();

    const auto loadsBefore = RendererSessionTestAccess::ObserveFakeBackend(*Session).MeshLoads;
    const auto releasesBefore = RendererSessionTestAccess::ObserveFakeBackend(*Session).MeshReleases;
    actor.set(scene::SceneRenderable{
        .Mesh = {.Value = "Meshes/alternate.gltf"},
        .Material = {.Value = "Textures/absent.png"},
    });
    EXPECT_TRUE(graphics.Frame(entry, drawable));
    EXPECT_EQ(observer->Last().Frame, FrameResult::kSkipped);
    const auto* records = RendererSessionTestAccess::Scenes(*Session).Find(Scene);
    EXPECT_FALSE(records->SyncComplete);
    bool retainedUnusedMesh = false;
    records->Meshes.Visit(
        [&](auto, const renderer::detail::SceneMesh& mesh)
        {
            const auto* key = std::get_if<std::string>(&mesh.Source);
            retainedUnusedMesh = retainedUnusedMesh || (key != nullptr && *key == "Meshes/alternate.gltf");
        });
    EXPECT_FALSE(retainedUnusedMesh);
    const auto& after = RendererSessionTestAccess::ObserveFakeBackend(*Session);
    EXPECT_EQ(after.MeshLoads, loadsBefore + 1U);
    EXPECT_EQ(after.MeshReleases, releasesBefore + 1U);
    ASSERT_EQ(Instances().size(), 1U);
    EXPECT_EQ(Instances().front().Value, first.Value);

    scene::AffineTransform moved;
    moved.Elements.at(12) = 0.6;
    actor.set(scene::SceneSpatial{.Local = moved, .Origin = {}});
    actor.set(scene::SceneRenderable{
        .Mesh = {.Value = "Meshes/alternate.gltf"},
        .Material = {.Value = "Textures/panel.png"},
    });
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    EXPECT_EQ(observer->Last().Frame, FrameResult::kPresentRequested);
    ASSERT_EQ(Instances().size(), 1U);
    EXPECT_EQ(Instances().front().Key, first.Key);
    EXPECT_NE(Instances().front().Value.Mesh, first.Value.Mesh);
    EXPECT_FLOAT_EQ(Instances().front().Value.World.Elements.at(12), 0.6F);
}

TEST_F(WorldRenderScene, ReportsMissingCompiledTextureAndKeepsSceneUnready)
{
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    const auto& native = (*world)->Native();
    native.component<scene::SceneRenderable>();
    native.component<scene::SceneSpatial>();
    const auto actor = native.entity();
    actor.set(
        scene::SceneRenderable{.Mesh = {.Value = "Meshes/panel.gltf"}, .Material = {.Value = "Textures/door.png"}});
    std::optional<SceneResourceFailure> failure;
    const auto invalid = (*bridge)->SyncWithDiagnostics(**world, *Session, failure);
    ASSERT_FALSE(invalid);
    ASSERT_TRUE(failure);
    EXPECT_EQ(failure->Kind, SceneResourceKind::kTexture);
    EXPECT_EQ(failure->Key, "Textures/door.png");
    EXPECT_EQ(failure->Cause, invalid.error());
    EXPECT_FALSE(RendererSessionTestAccess::Scenes(*Session).Find(Scene)->SyncComplete);

    actor.set(
        scene::SceneRenderable{.Mesh = {.Value = "Meshes/panel.gltf"}, .Material = {.Value = "Textures/panel.png"}});
    ASSERT_TRUE((*bridge)->SyncWithDiagnostics(**world, *Session, failure));
    EXPECT_FALSE(failure);
    EXPECT_TRUE(RendererSessionTestAccess::Scenes(*Session).Find(Scene)->SyncComplete);
}

TEST_F(WorldRenderScene, DocumentFrameSupportsExplicitReopenAfterSceneRecoveryPause)
{
    ASSERT_TRUE(Session->Detach(renderer::SurfaceId{1}));
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    auto assets = SceneAssets();
    assets.AssetFiles.erase("Meshes/alternate.gltf");
    detail::GraphicsApplication graphics(*Session, std::move(assets));
    auto game = std::make_unique<SceneFrameGame>(**bridge, **world, Scene);
    auto* observer = game.get();
    GameEntry entry(std::move(game));
    const auto drawable = FakeDrawable();
    const auto& native = (*world)->Native();
    native.component<scene::SceneRenderable>();
    const auto actor = native.entity().set(scene::SceneRenderable{
        .Mesh = {.Value = "Meshes/alternate.gltf"},
        .Material = {.Value = "Textures/panel.png"},
    });
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    ASSERT_EQ(observer->Last().Frame, FrameResult::kPresentRequested);
    ASSERT_EQ(Instances().size(), 1U);
    const auto first = Instances().front();

    observer->SetReopen(true);
    EXPECT_TRUE(graphics.Frame(entry, drawable));
    EXPECT_EQ(observer->Last().Frame, FrameResult::kSkipped);
    EXPECT_TRUE(Session->RecoveryError());

    actor.set(
        scene::SceneRenderable{.Mesh = {.Value = "Meshes/panel.gltf"}, .Material = {.Value = "Textures/panel.png"}});
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    EXPECT_EQ(observer->Last().Frame, FrameResult::kSkipped);
    ASSERT_EQ(Instances().size(), 1U);
    const auto corrected = Instances().front();
    EXPECT_NE(corrected.Value.Mesh, first.Value.Mesh);
    EXPECT_TRUE(Session->RecoveryError());

    observer->SetReopen(false);
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    observer->SetReopen(true);
    ASSERT_TRUE(graphics.Frame(entry, drawable));
    EXPECT_TRUE(observer->Last().Reopened);
    EXPECT_EQ(observer->Last().Frame, FrameResult::kPresentRequested);
    EXPECT_FALSE(Session->RecoveryError());
    ASSERT_EQ(Instances().size(), 1U);
    EXPECT_EQ(Instances().front().Key, first.Key);
    EXPECT_EQ(Instances().front().Value, corrected.Value);
}

TEST_F(WorldRenderScene, SyncIgnoresDisabledAndUnqueryableInstances)
{
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    const auto& native = (*world)->Native();
    native.component<WorldMeshInstance>().add(EcsCanToggle);
    native.entity().add(EcsNotQueryable).set(WorldMeshInstance{Desc});
    const auto visible = native.entity().set(WorldMeshInstance{Desc});
    const auto disabled = native.entity().set(WorldMeshInstance{Desc});
    disabled.disable();
    const auto toggled = native.entity().set(WorldMeshInstance{Desc});
    toggled.disable<WorldMeshInstance>();

    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    ASSERT_EQ(Instances().size(), 1U);
    visible.disable();
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    EXPECT_TRUE(Instances().empty());
    disabled.enable();
    toggled.enable<WorldMeshInstance>();
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    EXPECT_EQ(Instances().size(), 2U);
}

TEST_F(WorldRenderScene, PartialUpdateGatesOnlyBoundSceneAndRecycledEntityGetsNewInstance)
{
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    const auto& native = (*world)->Native();
    auto character = Desc;
    character.World.Elements.at(12) = 3;
    const auto wall = native.entity().set(WorldMeshInstance{Desc});
    const auto actor = native.entity().set(WorldMeshInstance{character});
    const auto actorId = actor.id();
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    const auto initial = Instances();
    ASSERT_EQ(initial.size(), 2U);
    const auto other = Session->CreateScene();
    ASSERT_TRUE(other);
    auto movedWall = Desc;
    movedWall.World.Elements.at(12) = 6;
    wall.set(WorldMeshInstance{movedWall});
    auto invalid = character;
    invalid.Material = {};
    actor.set(WorldMeshInstance{invalid});
    EXPECT_FALSE((*bridge)->Sync(**world, *Session));
    const auto partial = Instances();
    ASSERT_EQ(partial.size(), 2U);
    EXPECT_EQ(partial.front().Key, initial.front().Key);
    EXPECT_EQ(partial.front().Value, movedWall);
    EXPECT_EQ(partial.back().Value, character);
    auto camera = renderer::RenderView{};
    camera.WorldToClip.Elements.at(12) = 0.5F;
    for (const auto& view : {renderer::RenderView{}, camera})
    {
        const auto rejected = Session->PresentScene(Scene, view, {});
        ASSERT_FALSE(rejected);
        EXPECT_EQ(renderer::GetRendererCause(rejected.error()), RendererError::kSceneSyncIncomplete);
    }
    const auto unaffected = Session->PresentScene(*other, camera, {});
    ASSERT_TRUE(unaffected);
    EXPECT_EQ(*unaffected, renderer::FrameResult::kPresentRequested);

    actor.destruct();
    const auto replacement = native.entity().set(WorldMeshInstance{character});
    EXPECT_EQ(ecs_strip_generation(replacement.id()), ecs_strip_generation(actorId));
    EXPECT_NE(replacement.id(), actorId);
    ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    const auto reconciled = Instances();
    ASSERT_EQ(reconciled.size(), 2U);
    EXPECT_EQ(reconciled.front().Key, initial.front().Key);
    EXPECT_NE(reconciled.back().Key, initial.back().Key);
    const auto recovered = Session->PresentScene(Scene, camera, {});
    ASSERT_TRUE(recovered);
    EXPECT_EQ(*recovered, renderer::FrameResult::kPresentRequested);
}

TEST_F(WorldRenderScene, ReportsFullIdentityOfForeignResourcesWithMatchingSlots)
{
    const auto world = World.TryBorrow();
    const auto bridge = Bridge.TryBorrow();
    ASSERT_TRUE(world);
    ASSERT_TRUE(bridge);
    const auto other = Session->CreateScene();
    ASSERT_TRUE(other);
    auto& store = RendererSessionTestAccess::Scenes(*Session);
    const auto mesh = store.RegisterMesh(*other, "other.bin");
    const auto texture = store.RegisterTexture(*other, "other.tex");
    ASSERT_TRUE(mesh);
    ASSERT_TRUE(texture);
    const auto material = Session->CreateMaterial(*other, *texture);
    ASSERT_TRUE(material);
    ASSERT_EQ(mesh->Key, Desc.Mesh.Key);
    ASSERT_EQ(material->Key, Desc.Material.Key);
    ASSERT_NE(*other, Scene);

    const auto actor =
        (*world)->Native().entity().set(WorldMeshInstance{{.Mesh = *mesh, .Material = *material, .World = Desc.World}});
    testing::internal::CaptureStderr();
    const auto synced = (*bridge)->Sync(**world, *Session);
    const auto diagnostic = testing::internal::GetCapturedStderr();

    ASSERT_FALSE(synced);
    EXPECT_EQ(renderer::GetRendererCause(synced.error()), RendererError::kInvalidReference);
    EXPECT_TRUE(diagnostic.contains(std::format("entity={}", actor.id()))) << diagnostic;
    EXPECT_TRUE(diagnostic.contains(std::format("target-scene={}:{}", Scene.Key.Index, Scene.Key.Generation)))
        << diagnostic;
    EXPECT_TRUE(diagnostic.contains(std::format("mesh(scene={}:{}, key={}:{})", other->Key.Index, other->Key.Generation,
                                                mesh->Key.Index, mesh->Key.Generation)))
        << diagnostic;
    EXPECT_TRUE(diagnostic.contains(std::format("material(scene={}:{}, key={}:{})", other->Key.Index,
                                                other->Key.Generation, material->Key.Index, material->Key.Generation)))
        << diagnostic;
}

TEST_F(WorldRenderScene, RetiresAfterSceneWasDestroyed)
{
    {
        const auto world = World.TryBorrow();
        const auto bridge = Bridge.TryBorrow();
        ASSERT_TRUE(world);
        ASSERT_TRUE(bridge);
        (*world)->Native().entity().set(WorldMeshInstance{Desc});
        ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    }
    ASSERT_TRUE(Session->DestroyScene(Scene));
    const auto next = Session->CreateScene();
    ASSERT_TRUE(next);
    ASSERT_TRUE(RetireWorld());
    const auto presented = Session->PresentScene(*next, {}, {});
    ASSERT_TRUE(presented);
    EXPECT_EQ(*presented, renderer::FrameResult::kPresentRequested);
}

TEST_F(WorldRenderScene, RetiresWithClosedGraphicsDevice)
{
    {
        const auto world = World.TryBorrow();
        const auto bridge = Bridge.TryBorrow();
        ASSERT_TRUE(world);
        ASSERT_TRUE(bridge);
        (*world)->Native().entity().set(WorldMeshInstance{Desc});
        ASSERT_TRUE((*bridge)->Sync(**world, *Session));
    }
    ASSERT_EQ(Instances().size(), 1U);
    ASSERT_TRUE(Session->Close());
    EXPECT_EQ(RendererSessionTestAccess::Scenes(*Session).Find(Scene), nullptr);
    ASSERT_TRUE(RetireWorld());
    EXPECT_FALSE(Scope.IsValid());
}
} // namespace
} // namespace pg::app::test
