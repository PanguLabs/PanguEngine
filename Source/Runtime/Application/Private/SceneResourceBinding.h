#pragma once

#include "RenderAssetBinding.h"
#include <RenderScene.h>
#include <Result.h>
#include <WorldRenderScene.h>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace pg::scene
{
struct AffineTransform;
struct SceneRenderable;
} // namespace pg::scene

namespace pg::renderer
{
class RendererSession;
}

namespace pg::app::detail
{
[[nodiscard]] Result<renderer::MeshTransform> ToMeshTransform(const scene::AffineTransform& transform) noexcept;

// 每个 RenderScene 独占逻辑资源标识。设备重开由 Renderer 重建这些标识对应的资源。
class SceneResourceBinding final
{
public:
    [[nodiscard]] RenderAssetBinding& Assets() noexcept { return Products; }
    [[nodiscard]] Result<renderer::InstanceDesc> Resolve(renderer::RendererSession& session, renderer::SceneId scene,
                                                         const scene::SceneRenderable& renderable,
                                                         const scene::AffineTransform& transform,
                                                         std::optional<SceneResourceFailure>* resourceFailure) noexcept;
    [[nodiscard]] Status Sweep(renderer::RendererSession& session, renderer::SceneId scene,
                               const std::set<renderer::MeshId>& meshes,
                               const std::set<renderer::MaterialId>& materials) noexcept;

private:
    RenderAssetBinding Products;
    struct TexturedMaterial
    {
        renderer::TextureId Texture;
        renderer::MaterialId Material;
    };

    std::map<std::string, renderer::MeshId, std::less<>> Meshes;
    std::map<std::string, TexturedMaterial, std::less<>> Materials;
};
} // namespace pg::app::detail
