#include <PanguApplication.h>

#include <expected>

namespace pg::app
{
Result<LoopControl> OnFrame(GraphicsContext& graphics) noexcept
{
    const auto scene = graphics.CreateScene();
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
    const auto mesh = graphics.LoadMesh(*scene, "Meshes/wall.gltf");
    if (!mesh)
    {
        return std::unexpected(mesh.error());
    }
    const auto texture = graphics.LoadTexture(*scene, "Textures/tile.png");
    if (!texture)
    {
        return std::unexpected(texture.error());
    }
    const auto material = graphics.CreateMaterial(*scene, *texture);
    if (!material)
    {
        return std::unexpected(material.error());
    }
    const auto instance = graphics.AddInstance(*scene, {.Mesh = *mesh, .Material = *material});
    if (!instance)
    {
        return std::unexpected(instance.error());
    }
    const auto frame = graphics.PresentScene(*scene, {}, {.A = 1});
    return frame ? Result<LoopControl>{LoopControl::kStop} : std::unexpected(frame.error());
}
} // namespace pg::app
