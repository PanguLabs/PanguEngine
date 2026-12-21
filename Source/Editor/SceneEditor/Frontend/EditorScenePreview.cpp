#include "EditorScenePreview.h"

#include "EditorOverlay.h"
#include "SceneEditorModule.h"
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldRenderScene.h>
#include <expected>
#include <format>
#include <imgui.h>
#include <initializer_list>
#include <optional>
#include <string>

namespace pg::editor
{
std::optional<SceneViewport> EditorScenePreview::Viewport(ImVec4 logical, const ImDrawData& draw,
                                                          renderer::PixelSize framebuffer)
{
    const auto pixels = EditorOverlay::ClipRect(draw, logical, framebuffer);
    if (pixels.Width == 0 || pixels.Height == 0)
    {
        return std::nullopt;
    }
    const auto width = static_cast<float>(framebuffer.Width);
    const auto height = static_cast<float>(framebuffer.Height);
    const auto scaleX = static_cast<float>(pixels.Width) / width;
    const auto scaleY = static_cast<float>(pixels.Height) / height;
    const auto centerX = (static_cast<float>(pixels.X) / width) + (scaleX * 0.5F);
    const auto centerY = (static_cast<float>(pixels.Y) / height) + (scaleY * 0.5F);
    const renderer::MeshTransform transform{
        .Elements =
            {
                scaleX,
                0,
                0,
                0,
                0,
                scaleY,
                0,
                0,
                0,
                0,
                1,
                0,
                (2 * centerX) - 1,
                1 - (2 * centerY),
                0,
                1,
            },
    };
    return SceneViewport{
        .Pixels = pixels,
        .View = {.WorldToClip = transform},
    };
}

pg::Status EditorScenePreview::Bind(const engine::EngineHost& host, renderer::RendererSession& renderer,
                                    module::ScopeHandle scope)
{
    const auto bridge = app::WorldRenderScene::Acquire(host, scope, kSceneEditorModuleId, kSceneEditorRenderBridge);
    if (!bridge)
    {
        Failure = bridge.error();
        return std::unexpected(*Failure);
    }
    const auto borrowed = bridge->TryBorrow();
    if (!borrowed)
    {
        Failure = borrowed.error();
        return std::unexpected(*Failure);
    }
    const auto scene = renderer.CreateScene();
    if (!scene)
    {
        Failure = scene.error();
        return std::unexpected(*Failure);
    }
    Scene = *scene;
    Bridge = *bridge;
    const auto bound = (*borrowed)->Bind(host, *scene);
    if (!bound)
    {
        Failure = bound.error();
        return bound;
    }
    Failure.reset();
    Bound = true;
    return {};
}

pg::Status EditorScenePreview::Sync(renderer::RendererSession& renderer, const module::ScopeAccess<ecs::World>& world)
{
    Ready = false;
    ResourceFailure.reset();
    if (!Bound)
    {
        return Failure ? pg::Status{std::unexpected(*Failure)} : pg::Status{};
    }
    const auto synced = [&] -> pg::Status
    {
        const auto bridge = Bridge.TryBorrow();
        if (!bridge)
        {
            return std::unexpected(bridge.error());
        }
        const auto borrowed = world.TryBorrow();
        if (!borrowed)
        {
            return std::unexpected(borrowed.error());
        }
        return (*bridge)->SyncWithDiagnostics(**borrowed, renderer, ResourceFailure);
    }();
    Ready = synced.has_value();
    Failure = synced ? std::nullopt : std::optional{synced.error()};
    return synced;
}

pg::Status EditorScenePreview::DetachBridge(renderer::RendererSession& renderer)
{
    Ready = false;
    if (Bound)
    {
        const auto bridge = Bridge.TryBorrow();
        if (!bridge)
        {
            return std::unexpected(bridge.error());
        }
        if (const auto detached = (*bridge)->Detach(renderer); !detached)
        {
            return detached;
        }
        Bound = false;
    }
    Bridge = {};
    return {};
}

void EditorScenePreview::ClearScene()
{
    Scene.reset();
    Failure.reset();
    ResourceFailure.reset();
}

pg::Status EditorScenePreview::Detach(renderer::RendererSession& renderer)
{
    if (const auto detached = DetachBridge(renderer); !detached)
    {
        return detached;
    }
    if (Scene)
    {
        if (const auto destroyed = renderer.DestroyScene(*Scene); !destroyed)
        {
            return destroyed;
        }
    }
    ClearScene();
    return {};
}

pg::Status EditorScenePreview::CloseRenderer(renderer::RendererSession& renderer, EditorScenePreview& preview,
                                             EditorScenePreview& game)
{
    // Close 即使返回旧设备的错误，也会清空场景并释放设备占用。此后桥接可归还旧实例。
    [[maybe_unused]] const auto closed = renderer.Close();
    for (auto* view : {&preview, &game})
    {
        if (const auto detached = view->DetachBridge(renderer); !detached)
        {
            return detached;
        }
        view->ClearScene();
    }
    return {};
}

pg::Status EditorScenePreview::RestartRenderer(renderer::RendererSession& renderer,
                                               const renderer::RendererOpenDesc& desc, EditorScenePreview& preview,
                                               EditorScenePreview& game)
{
    return CloseRenderer(renderer, preview, game).and_then([&] { return renderer.Open(desc); });
}

std::string EditorScenePreview::Diagnostic() const
{
    if (ResourceFailure)
    {
        const auto& failure = *ResourceFailure;
        return std::format("Preview needs compiled {} {}\nRenderer error {:x}/{}",
                           failure.Kind == app::SceneResourceKind::kMesh ? "mesh" : "texture", failure.Key,
                           failure.Cause.Domain().Value(), failure.Cause.Code());
    }
    return Failure ? std::format("Preview synchronization failed ({:x}/{})", Failure->Domain().Value(), Failure->Code())
                   : std::string{};
}
} // namespace pg::editor
