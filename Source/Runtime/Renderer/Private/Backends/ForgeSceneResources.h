#pragma once

#include "../SceneDrawData.h"

#include <Error.h>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string_view>

struct Texture;
struct Queue;
struct Renderer;
struct Buffer;

namespace pg::renderer::detail
{
inline constexpr NativeErrorSourceId kVkResultSource{0x766b726573756c74ULL};

[[nodiscard]] bool HasNativeBuffer(const Buffer* buffer) noexcept;

struct ForgeSceneMeshBuffers
{
    Buffer* Indices;
    Buffer* Positions;
    Buffer* Texcoords;
};

class ForgeSceneResources final
{
public:
    [[nodiscard]] Status LoadMesh(MeshId id, std::string_view member, Queue* queue, Renderer& device) noexcept;
    [[nodiscard]] Status LoadTexture(TextureId id, std::string_view member, Queue* queue, Renderer& device) noexcept;
    [[nodiscard]] const SceneMeshLayout& MeshLayout(MeshId id) const noexcept;
    [[nodiscard]] std::optional<ForgeSceneMeshBuffers> FindMesh(MeshId id) const noexcept;
    [[nodiscard]] Texture* FindTexture(TextureId id) const noexcept;
    void Release(MeshId id, Queue* queue) noexcept;
    void Release(TextureId id, Queue* queue) noexcept;
    void Clear(Queue* queue) noexcept;

private:
    struct Remove
    {
        void operator()(Buffer* value) const noexcept;
        void operator()(Texture* value) const noexcept;
    };

    struct Mesh
    {
        std::array<std::unique_ptr<Buffer, Remove>, 3> Buffers;
        SceneMeshLayout Layout;
    };

    std::map<MeshId, Mesh> Meshes;
    std::map<TextureId, std::unique_ptr<Texture, Remove>> Textures;
};
} // namespace pg::renderer::detail
