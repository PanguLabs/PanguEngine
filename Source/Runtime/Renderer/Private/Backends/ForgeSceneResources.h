#pragma once

#include "../FrameBackend.h"
#include "../SceneDrawData.h"
#include "../SceneTransfers.h"

#include <Error.h>
#include <Result.h>
#include <cstdint>
#include <expected>
#include <utility>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string_view>

struct Sampler;
struct Texture;
struct TextureDesc;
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

using ConstantPixel = std::array<unsigned char, 4>;

// 设备级常量不占用场景 ID。整套创建成功才发布，局部失败按资源创建逆序释放。
template <typename Image, typename Storage, typename Filter>
struct DeviceConstants
{
    Image Black;
    Image White;
    Storage Zero;
    Filter DefaultSampler;

    [[nodiscard]] static Result<DeviceConstants> Create(auto texture, auto buffer, auto sampler) noexcept
    {
        auto black = texture(ConstantPixel{0, 0, 0, 255});
        if (!black)
        {
            return std::unexpected(black.error());
        }
        auto white = texture(ConstantPixel{255, 255, 255, 255});
        if (!white)
        {
            return std::unexpected(white.error());
        }
        auto zero = buffer(std::uint32_t{0});
        if (!zero)
        {
            return std::unexpected(zero.error());
        }
        auto filter = sampler();
        if (!filter)
        {
            return std::unexpected(filter.error());
        }
        return DeviceConstants{
            .Black = std::move(*black),
            .White = std::move(*white),
            .Zero = std::move(*zero),
            .DefaultSampler = std::move(*filter),
        };
    }
};

class ForgeSceneResources final
{
public:
    [[nodiscard]] Status CreateDefaults(Renderer& device, Queue* graphics) noexcept;
    void ReleaseDefaults() noexcept { Defaults.reset(); }

    struct UploadContext
    {
        Queue* Graphics;
        Renderer* Device;
        SceneTransfers* Transfers;
    };

    [[nodiscard]] Result<ResourceCommit> LoadMesh(MeshId id, std::string_view member, UploadContext context) noexcept;
    [[nodiscard]] Result<ResourceCommit> LoadTexture(TextureId id, std::string_view member,
                                                     UploadContext context) noexcept;
    [[nodiscard]] Result<ResourceCommit> PrepareMesh(MeshId id, const MeshInput& input, SceneMeshLayout layout,
                                                     UploadContext context) noexcept;
    [[nodiscard]] Result<ResourceCommit> PrepareTexture(TextureId id, const TextureInput& input,
                                                        UploadContext context) noexcept;
    [[nodiscard]] Status Record(const SceneDrawData& scene, FrameCommands& commands) const noexcept;
    [[nodiscard]] const SceneMeshLayout& MeshLayout(MeshId id) const noexcept;
    [[nodiscard]] std::optional<ForgeSceneMeshBuffers> FindMesh(MeshId id) const noexcept;
    [[nodiscard]] Texture* FindTexture(TextureId id) const noexcept;
    void Release(MeshId id, SceneTransfers& transfers) noexcept;
    void Release(TextureId id, SceneTransfers& transfers) noexcept;
    void Clear() noexcept;

private:
    struct Remove
    {
        void operator()(Buffer* value) const noexcept;
        void operator()(Texture* value) const noexcept;
    };

    struct RemoveSampler
    {
        Renderer* Device;
        void operator()(Sampler* value) const noexcept;
    };
    using Image = std::unique_ptr<Texture, Remove>;
    using Storage = std::unique_ptr<Buffer, Remove>;
    using Filter = std::unique_ptr<Sampler, RemoveSampler>;
    using Constants = DeviceConstants<Image, Storage, Filter>;
    std::optional<Constants> Defaults;
    template <typename ReadRow>
    [[nodiscard]] static Result<Image> CreateTexture(TextureDesc desc, UploadContext context, ReadRow readRow) noexcept;

    struct Mesh
    {
        std::array<std::unique_ptr<Buffer, Remove>, 3> Buffers;
        SceneMeshLayout Layout;
    };

    template <typename Fill>
    [[nodiscard]] Result<ResourceCommit> UploadMesh(MeshId id, SceneMeshLayout layout, UploadContext context,
                                                    Fill fill) noexcept;
    template <typename ReadRow>
    [[nodiscard]] Result<ResourceCommit> UploadTexture(TextureId id, TextureDesc desc, UploadContext context,
                                                       ReadRow readRow) noexcept;

    // 强类型视图的有效期由 SceneTransfers 唯一持有的分配控制。
    template <typename T>
    struct Binding
    {
        AllocationKey Key;
        T* View;
    };
    std::map<MeshId, Binding<Mesh>> Meshes;
    std::map<TextureId, Binding<Texture>> Textures;
};
} // namespace pg::renderer::detail
