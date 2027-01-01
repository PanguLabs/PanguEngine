#pragma once

#include <AssetIdentityTypes.h>
#include <OverlayDraw.h>
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <WorldRenderScene.h>
#include <optional>
#include <span>
#include <string>

struct ImDrawData;
struct ImVec4;

namespace pg::engine
{
class EngineHost;
}

namespace pg::editor
{
struct SceneViewport
{
    renderer::OverlayRect Pixels;
    renderer::RenderView View;
};

// 每个预览或试玩 World 持有一份绑定。解除绑定后才能退休 World。
class EditorScenePreview final
{
public:
    [[nodiscard]] static std::optional<SceneViewport> Viewport(ImVec4 logical, const ImDrawData& draw,
                                                               renderer::PixelSize framebuffer);
    [[nodiscard]] pg::Status Bind(const engine::EngineHost& host, renderer::RendererSession& renderer,
                                  module::ScopeHandle scope);
    [[nodiscard]] pg::Status Sync(renderer::RendererSession& renderer, const module::ScopeAccess<ecs::World>& world,
                                  bool preview = true);
    [[nodiscard]] pg::Status Detach(renderer::RendererSession& renderer);
    // Close 退休 GPU 场景后，归还仍绑定到该代次的 World。
    [[nodiscard]] static pg::Status CloseRenderer(renderer::RendererSession& renderer, EditorScenePreview& preview,
                                                  EditorScenePreview& game);
    [[nodiscard]] std::optional<renderer::SceneId> Drawable() const noexcept { return Ready ? Scene : std::nullopt; }
    [[nodiscard]] bool ProductsReady() const noexcept { return Ready && !ResourceFailure && !Failure; }
    [[nodiscard]] std::span<const asset::ProductId> Substitutions() const noexcept
    {
        return ResourceFailure ? std::span<const asset::ProductId>{ResourceFailure->Substitutions}
                               : std::span<const asset::ProductId>{};
    }
    [[nodiscard]] std::string Diagnostic() const;

private:
    [[nodiscard]] pg::Status DetachBridge(renderer::RendererSession& renderer);
    void ClearScene();

    module::ScopeAccess<app::WorldRenderScene> Bridge;
    std::optional<renderer::SceneId> Scene;
    std::optional<app::SceneResourceFailure> ResourceFailure;
    std::optional<Error> Failure;
    bool Bound{};
    bool Ready{};
};

// 初次打开和恢复复用同一描述，宿主在两者期间都保活原生表面。
class EditorRenderDevice final
{
public:
    explicit EditorRenderDevice(renderer::RendererOpenDesc desc);
    [[nodiscard]] pg::Status Open(renderer::RendererSession& renderer) const;
    [[nodiscard]] pg::Status Restart(renderer::RendererSession& renderer, EditorScenePreview& preview,
                                     EditorScenePreview& game) const;

private:
    renderer::RendererOpenDesc Desc;
};
} // namespace pg::editor
