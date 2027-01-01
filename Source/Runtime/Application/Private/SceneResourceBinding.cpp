#include "SceneResourceBinding.h"

#include <Error.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneTransform.h>
#include <WorldRenderScene.h>
#include <algorithm>
#include <cmath>
#include <expected>
#include <limits>
#include <optional>
#include <set>
#include <string>

namespace pg::app::detail
{
namespace
{
void RecordFailure(std::optional<SceneResourceFailure>* failure, SceneResourceKind kind, const std::string& key,
                   Error cause)
{
    if (failure != nullptr && !*failure)
    {
        failure->emplace(SceneResourceFailure{.Kind = kind, .Key = key, .Cause = cause, .Substitutions = {}});
    }
}
} // namespace

Result<renderer::MeshTransform> ToMeshTransform(const scene::AffineTransform& transform) noexcept
{
    renderer::MeshTransform world;
    if (!transform.IsValid() || std::ranges::any_of(transform.Elements, [](double value)
                                                    { return std::abs(value) > std::numeric_limits<float>::max(); }))
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kInvalidReference));
    }
    std::ranges::transform(transform.Elements, world.Elements.begin(),
                           [](double value) { return static_cast<float>(value); });

    return world;
}

Result<renderer::InstanceDesc>
SceneResourceBinding::Resolve(renderer::RendererSession& session, renderer::SceneId scene,
                              const scene::SceneRenderable& renderable, const scene::AffineTransform& transform,
                              std::optional<SceneResourceFailure>* resourceFailure) noexcept
{
    if (renderable.Mesh.Product || renderable.Material.Product)
    {
        return Products.Resolve(session, scene, renderable, transform, resourceFailure);
    }
    const auto world = ToMeshTransform(transform);
    if (!world)
    {
        return std::unexpected(world.error());
    }
    auto mesh = Meshes.find(renderable.Mesh.Value);
    if (mesh == Meshes.end())
    {
        const auto loaded = session.LoadMesh(scene, renderable.Mesh.Value);
        if (!loaded)
        {
            RecordFailure(resourceFailure, SceneResourceKind::kMesh, renderable.Mesh.Value, loaded.error());
            return std::unexpected(loaded.error());
        }
        mesh = Meshes.try_emplace(renderable.Mesh.Value, *loaded).first;
    }
    auto material = Materials.find(renderable.Material.Value);
    if (material == Materials.end())
    {
        const auto texture = session.LoadTexture(scene, renderable.Material.Value);
        if (!texture)
        {
            RecordFailure(resourceFailure, SceneResourceKind::kTexture, renderable.Material.Value, texture.error());
            return std::unexpected(texture.error());
        }
        material =
            Materials.try_emplace(renderable.Material.Value, TexturedMaterial{.Texture = *texture, .Material = {}})
                .first;
    }
    auto& record = material->second;
    if (record.Material == renderer::MaterialId{})
    {
        const auto created = session.CreateMaterial(scene, record.Texture);
        if (!created)
        {
            RecordFailure(resourceFailure, SceneResourceKind::kTexture, renderable.Material.Value, created.error());
            return std::unexpected(created.error());
        }
        record.Material = *created;
    }
    return renderer::InstanceDesc{.Mesh = mesh->second, .Material = record.Material, .World = *world};
}

Status SceneResourceBinding::Sweep(renderer::RendererSession& session, renderer::SceneId scene,
                                   const std::set<renderer::MeshId>& meshes,
                                   const std::set<renderer::MaterialId>& materials) noexcept
{
    Status outcome;
    const auto release = [&outcome](const Status& result)
    {
        if (!result && outcome)
        {
            outcome = result;
        }
        return result.has_value();
    };
    for (auto it = Materials.begin(); it != Materials.end();)
    {
        auto& record = it->second;
        if (materials.contains(record.Material))
        {
            ++it;
            continue;
        }
        if (record.Material != renderer::MaterialId{})
        {
            if (!release(session.RetireSceneResource(scene, record.Material)))
            {
                ++it;
                continue;
            }
            record.Material = {};
        }
        if (release(session.RetireSceneResource(scene, record.Texture)))
        {
            it = Materials.erase(it);
        }
        else
        {
            ++it;
        }
    }
    std::erase_if(
        Meshes, [&](const auto& entry)
        { return !meshes.contains(entry.second) && release(session.RetireSceneResource(scene, entry.second)); });
    return outcome;
}
} // namespace pg::app::detail
