#pragma once

#include <RendererTypes.h>

#include <compare>
#include <cstddef>
#include <cstdint>

namespace pg::renderer
{
namespace detail
{
struct RenderSlot
{
    std::size_t Index{};
    std::uint64_t Generation{};
    constexpr auto operator<=>(const RenderSlot&) const noexcept = default;
};
} // namespace detail

// 默认构造的标识始终无效。拷贝标识不会增加资源的引用计数。
struct SceneId
{
    detail::RenderSlot Key;
    constexpr auto operator<=>(const SceneId&) const noexcept = default;
};

namespace detail
{
template <typename Tag>
struct SceneResourceId
{
    SceneId Scene;
    RenderSlot Key;
    constexpr auto operator<=>(const SceneResourceId&) const noexcept = default;
};
struct MeshTag;
struct TextureTag;
struct MaterialTag;
struct InstanceTag;
} // namespace detail

using MeshId = detail::SceneResourceId<detail::MeshTag>;
using TextureId = detail::SceneResourceId<detail::TextureTag>;
using MaterialId = detail::SceneResourceId<detail::MaterialTag>;
using InstanceId = detail::SceneResourceId<detail::InstanceTag>;

struct InstanceDesc
{
    MeshId Mesh;
    MaterialId Material;
    MeshTransform World;

    [[nodiscard]] constexpr bool operator==(const InstanceDesc& other) const noexcept
    {
        return Mesh == other.Mesh && Material == other.Material && World.Elements == other.World.Elements;
    }
};

struct RenderView
{
    MeshTransform WorldToClip;
};
} // namespace pg::renderer
