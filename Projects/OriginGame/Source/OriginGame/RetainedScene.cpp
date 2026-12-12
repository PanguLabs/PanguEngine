#include "RetainedScene.h"
#include "OriginGameModule.h"

#include <PanguApplication.h>
#include <PanguPlatform.h>
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>
#include <ScopeIdentity.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>

#include <array>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <print>
#include <string_view>
#include <system_error>

#if PG_PLATFORM_ANDROID
#include <sys/system_properties.h>
#endif

namespace pg::project::OriginGame
{
namespace
{
renderer::MeshTransform Transform(float sx, float sy, float x, float y, float z) noexcept
{
    return {.Elements = {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, 1, 0, x, y, z, 1}};
}

bool HasSignal(const char* name) noexcept
{
    std::error_code error;
    return std::filesystem::exists(name, error);
}

#if PG_PLATFORM_ANDROID
bool AndroidCommandIs(std::string_view expected) noexcept
{
    std::array<char, PROP_VALUE_MAX> command{};
    __system_property_get("debug.pangu.retained_scene", command.data());
    return std::string_view{command.data()} == expected;
}
#endif

constexpr app::LinearColor kQuadColor{.G = 1, .A = 1};
constexpr renderer::IndexedQuad kQuad{
    .Vertices = std::to_array<app::TriangleVertex>({
        {.X = -0.6F, .Y = -0.6F, .Color = kQuadColor},
        {.X = 0.6F, .Y = -0.6F, .Color = kQuadColor},
        {.X = 0.6F, .Y = 0.6F, .Color = kQuadColor},
        {.X = -0.6F, .Y = 0.6F, .Color = kQuadColor},
    }),
    .Indices = {0, 1, 2, 0, 2, 3},
};
constexpr app::LinearColor kTriangleColor{.R = 1, .A = 1};
constexpr auto kTriangle = std::to_array<app::TriangleVertex>({
    {.X = -0.8F, .Y = -0.6F, .Color = kTriangleColor},
    {.X = 0.8F, .Y = -0.6F, .Color = kTriangleColor},
    {.X = 0, .Y = 0.8F, .Color = kTriangleColor},
});

} // namespace

RetainedScene::RetainedScene() noexcept
#if PG_PLATFORM_ANDROID
    : Observing(AndroidCommandIs("run"))
#else
    : Observing(HasSignal("observe-scenes"))
#endif
    , Reverse(Observing && HasSignal("reverse-order"))
{
}

bool RetainedScene::Signal(const char* name) const noexcept { return Observing && HasSignal(name); }

bool RetainedScene::StopRequested() const noexcept
{
#if PG_PLATFORM_ANDROID
    return AndroidCommandIs("stop");
#else
    return Signal("stop");
#endif
}

Status RetainedScene::BindWorld(const engine::EngineHost& host, module::ScopeHandle scope) noexcept
{
    const auto world = ecs::AcquireWorld(host, scope);
    if (!world)
    {
        return std::unexpected(world.error());
    }
    const auto bridge = app::WorldRenderScene::Acquire(host, scope, kModuleId, kBridgeDeclaration);
    if (!bridge)
    {
        return std::unexpected(bridge.error());
    }
    const auto borrowed = world->TryBorrow();
    if (!borrowed)
    {
        return std::unexpected(borrowed.error());
    }
    (*borrowed)->Native().component<app::WorldMeshInstance>();
    Host = &host;
    WorldAccess = *world;
    BridgeAccess = *bridge;
    return {};
}
const renderer::IndexedQuad* RetainedScene::GetQuad() noexcept { return &kQuad; }
Result<app::LoopControl> RetainedScene::Frame(app::GraphicsContext& graphics) noexcept
{
    const auto world = WorldAccess.TryBorrow();
    if (!world)
    {
        return std::unexpected(world.error());
    }
    const auto bridge = BridgeAccess.TryBorrow();
    if (!bridge)
    {
        return std::unexpected(bridge.error());
    }
    auto& native = (*world)->Native();
    if (!Initialized)
    {
        if (const auto ready = Initialize(graphics, native, **bridge); !ready)
        {
            return std::unexpected(ready.error());
        }
        Initialized = true;
    }
    if (!Reopened && Signal("reopen"))
    {
        if (const auto reopened = graphics.ReopenGraphics(); !reopened)
        {
            return std::unexpected(reopened.error());
        }
        Reopened = true;
        std::println("scene reopened");
        std::fflush(stdout);
    }
    const bool move = !Moved && Signal("move");
    const bool small = Signal("small");
    if (FrontEntity != 0 && (move || small != Small))
    {
        if (move)
        {
            Front.World = Transform(0.4F, 0.45F, -0.45F, 0.45F, 0.8F);
            Front.Material = Tile;
            Moved = true;
        }
        auto instance = Front;
        if (small)
        {
            instance.Mesh = Panel;
            instance.Material = Brick;
            instance.World = Transform(0.028F, 0.014F, 0.25F, 0, 0.8F);
        }
        native.entity(FrontEntity).set(app::WorldMeshInstance{instance});
        Small = small;
    }
    if (!TailAdded && Signal("bin-tail"))
    {
        // 每个右半面板有两个三角，超出首个 64 三角分派块。
        renderer::InstanceDesc panel{
            .Mesh = Panel,
            .Material = Tile,
            .World = Transform(0.26F, 0.34F, 0.55F, 0, 0.4F),
        };
        for (unsigned i = 0; i < 65; ++i)
        {
            native.entity().set(app::WorldMeshInstance{panel});
        }
        panel.Material = Brick;
        panel.World = Transform(0.26F, 0.34F, 0.55F, 0, 0.95F);
        native.entity().set(app::WorldMeshInstance{panel});
        TailAdded = true;
    }
    if (FrontEntity != 0 && Signal("delete-front"))
    {
        native.entity(FrontEntity).destruct();
        FrontEntity = 0;
    }
    if (const auto synced = graphics.SyncWorldScene(**bridge, **world); !synced)
    {
        return std::unexpected(synced.error());
    }
    const bool shifted =
        (Signal("reopen-camera") && !Signal("reopen-camera-reset")) || (Signal("camera") && !Signal("reset-camera"));
    const float camera = shifted ? -0.5F : 0.0F;
    const renderer::RenderView view{.WorldToClip = Transform(1, 1, camera, 0, 0)};
    const auto frame = [&]
    {
        if (Signal("legacy-mesh"))
        {
            return graphics.PresentIndexedMesh({.A = 1}, Transform(0.5F, 0.5F, 0.5F, 0, 0));
        }
        if (Signal("legacy-triangle"))
        {
            return graphics.PresentTriangle({.A = 1}, kTriangle);
        }
        if (Signal("direct-scene"))
        {
            return graphics.PresentScene(Direct, view, {.A = 1});
        }
        return graphics.PresentScene(Signal("empty") && !TailAdded ? Empty : Scene, view, {.A = 1});
    }();
    if (!frame)
    {
        return std::unexpected(frame.error());
    }
    if (!Observing)
    {
        return app::LoopControl::kContinue;
    }
    if (*frame == app::FrameResult::kPresentRequested)
    {
        std::println("scene present-request-progress={}", ++Requests);
        std::fflush(stdout);
    }
    else if (*frame == app::FrameResult::kSkipped)
    {
        ++Skipped;
    }
    if (StopRequested())
    {
        std::println("scene present-requests={} skipped={} failures=0", Requests, Skipped);
        return app::LoopControl::kStop;
    }
    return app::LoopControl::kContinue;
}

Status RetainedScene::Initialize(app::GraphicsContext& graphics, flecs::world& world,
                                 app::WorldRenderScene& bridge) noexcept
{
    const auto scene = graphics.CreateScene();
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
    Scene = *scene;
    if (const auto bound = bridge.Bind(*Host, Scene); !bound)
    {
        return bound;
    }
    const auto empty = graphics.CreateScene();
    if (!empty)
    {
        return std::unexpected(empty.error());
    }
    Empty = *empty;
    const auto mesh = graphics.LoadMesh(Scene, "Meshes/wall.gltf");
    if (!mesh)
    {
        return std::unexpected(mesh.error());
    }
    const auto panel = graphics.LoadMesh(Scene, "Meshes/right-panel.gltf");
    if (!panel)
    {
        return std::unexpected(panel.error());
    }
    Panel = *panel;
    const auto material = [&](const char* key) -> Result<renderer::MaterialId>
    {
        const auto texture = graphics.LoadTexture(Scene, key);
        if (!texture)
        {
            return std::unexpected(texture.error());
        }
        return graphics.CreateMaterial(Scene, *texture);
    };
    const auto brick = material("Textures/brick.png");
    if (!brick)
    {
        return std::unexpected(brick.error());
    }
    const auto tile = material("Textures/tile.png");
    if (!tile)
    {
        return std::unexpected(tile.error());
    }
    Brick = *brick;
    Tile = *tile;
    Front = {.Mesh = *mesh, .Material = Brick, .World = Transform(0.4F, 0.45F, -0.2F, 0, 0.8F)};
    const renderer::InstanceDesc back{
        .Mesh = *mesh,
        .Material = *tile,
        .World = Transform(0.45F, 0.45F, 0.2F, 0, 0.3F),
    };
    for (const bool front : {Reverse, !Reverse})
    {
        const auto entity = world.entity().set(app::WorldMeshInstance{front ? Front : back});
        if (front)
        {
            FrontEntity = entity.id();
        }
    }
    const auto direct = graphics.CreateScene();
    if (!direct)
    {
        return std::unexpected(direct.error());
    }
    Direct = *direct;
    const auto directMesh = graphics.LoadMesh(Direct, "Meshes/wall.gltf");
    if (!directMesh)
    {
        return std::unexpected(directMesh.error());
    }
    const auto directTexture = graphics.LoadTexture(Direct, "Textures/tile.png");
    if (!directTexture)
    {
        return std::unexpected(directTexture.error());
    }
    const auto directMaterial = graphics.CreateMaterial(Direct, *directTexture);
    if (!directMaterial)
    {
        return std::unexpected(directMaterial.error());
    }
    const auto directInstance =
        graphics.AddInstance(Direct, {.Mesh = *directMesh, .Material = *directMaterial, .World = back.World});
    return directInstance ? Status{} : std::unexpected(directInstance.error());
}
} // namespace pg::project::OriginGame
