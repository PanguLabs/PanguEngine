#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>

namespace pg::renderer
{
struct OverlayTextureId
{
    std::uint64_t DeviceGeneration{};
    // 由调用者分配，同一设备代次内使用唯一的非零值。
    std::uint64_t Value{};
    auto operator<=>(const OverlayTextureId&) const = default;
};

struct OverlayRect
{
    std::uint32_t X{};
    std::uint32_t Y{};
    std::uint32_t Width{};
    std::uint32_t Height{};
};

struct OverlayVertex
{
    // 交换链像素坐标，原点在左上角。
    float X{};
    float Y{};
    float U{};
    float V{};
    // RGB 使用 sRGB，Alpha 使用线性值。
    std::array<std::uint8_t, 4> Color{};
};

struct OverlayRange
{
    std::uint32_t FirstIndex{};
    std::uint32_t IndexCount{};
    std::uint32_t BaseVertex{};
    OverlayRect Clip;
    OverlayTextureId Texture;
};

enum class OverlayAtlasUpdateKind : std::uint8_t
{
    kCreate,
    kUpdate,
    kDestroy,
};

struct OverlayAtlasUpdate
{
    OverlayAtlasUpdateKind Kind{};
    OverlayTextureId Texture;
    // 创建时从原点上传全图。更新时 Pixels 从区域首像素开始，RowPitch 是相邻行的字节距离。
    // 销毁只使用 Texture。多个请求按顺序应用，绘制读取该批次完成后的纹理。
    OverlayRect Region;
    std::size_t RowPitch{};
    std::span<const std::byte> Pixels;
};

struct OverlayDraw
{
    // 所有 span 及更新中的 RGBA8 像素借用至 PresentOverlay 返回。
    std::span<const OverlayVertex> Vertices;
    std::span<const std::uint32_t> Indices;
    std::span<const OverlayRange> Ranges;
    std::span<const OverlayAtlasUpdate> AtlasUpdates;
};
} // namespace pg::renderer
