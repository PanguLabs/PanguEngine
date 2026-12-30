#pragma once

#include <RenderScene.h>
#include <Result.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace pg::renderer
{
// Pin 的控制块保护全部只读视图，直到宿主领取上传读取结束通知。
using InputPin = std::shared_ptr<const void>;

// 小端紧密排列，允许非对齐。每条绘制记录为五个 32 位字，位置为 float3，UV 为 half2。
struct MeshInput
{
    std::span<const std::byte> Draws;
    std::span<const std::byte> Indices;
    std::span<const std::byte> Positions;
    std::span<const std::byte> Texcoords;
    std::uint32_t DrawCount{};
    std::uint32_t IndexCount{};
    std::uint32_t IndexStride{};
    std::uint32_t VertexCount{};
    InputPin Pin;
};

// 单层二维 RGBA8 sRGB，逐行紧密排列。
struct TextureInput
{
    std::uint32_t Width{};
    std::uint32_t Height{};
    std::span<const std::byte> Pixels;
    InputPin Pin;
};

// 按值保活已提交的恢复来源。仅由会话线程同步调用，回调不得重入会话。
template <class T>
struct SceneSource
{
    std::function<Result<T>()> Reopen;
};

// Upload 为空时仅迁移来源。纹理的 Id 为空时预留新槽，必须同时提供上传输入。
// 已有纹理的 Upload 和 Source 均为空时仅供材质引用，不覆盖该纹理组独立提交的来源。
template <class IdType, class Input>
struct SceneResourceChange
{
    IdType Id;
    std::optional<Input> Upload;
    SceneSource<Input> Source;
};
using MeshChange = SceneResourceChange<MeshId, MeshInput>;
using TextureChange = SceneResourceChange<TextureId, TextureInput>;

struct MaterialChange
{
    MaterialId Id;
    std::size_t TextureIndex{};
};

struct SceneChangeDesc
{
    SceneId Scene;
    std::span<const MeshChange> Meshes;
    std::span<const TextureChange> Textures;
    // TextureIndex 对应本次 Textures，多个材质可指向同一个候选。
    std::span<const MaterialChange> Materials;
    std::span<const TextureId> Retire;
    // 允许独立材质组共享原槽。仅最后一次解除引用时才退役。
    bool RetireIfUnused{};
};

// 会话线程独占。准备返回前完成输入读取，销毁未提交的候选即撤销。
class SceneChange
{
public:
    SceneChange() = default;
    virtual ~SceneChange() = default;
    SceneChange(const SceneChange&) = delete;
    SceneChange& operator=(const SceneChange&) = delete;
    SceneChange(SceneChange&&) = delete;
    SceneChange& operator=(SceneChange&&) = delete;
    // 与描述的 Textures 同序。新增 ID 发布前只允许其他候选预备引用，发布后才能通过其 Validate。
    [[nodiscard]] virtual std::span<const TextureId> TextureIds() const noexcept = 0;
    [[nodiscard]] virtual bool WasRetired(TextureId id) const noexcept = 0;
    [[nodiscard]] virtual Status Validate() const noexcept = 0;
    // 调用方须在同一安全点验证全部相关场景，期间不得重入会话。
    virtual void Commit() noexcept = 0;
};
} // namespace pg::renderer
