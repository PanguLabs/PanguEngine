#include "FakeFrameBackend.h"
#include "RenderSceneStore.h"
#include "RendererDeclaration.h"

#include <EcsModule.h>
#include <EngineHost.h>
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
#include <utility>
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
                                         // RendererSession 不可移动，须在分配时直接构造。
                                         // NOLINTNEXTLINE(modernize-make-unique)
                                         auto session = std::unique_ptr<RendererSession>{new RendererSession(
                                             RendererSessionTestAccess::Make(std::make_unique<FakeFrameBackend>()))};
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
        ASSERT_TRUE(Session->Open());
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
