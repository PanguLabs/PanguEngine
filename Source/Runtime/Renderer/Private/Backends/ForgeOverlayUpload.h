#pragma once

#include <OverlayDraw.h>
#include <RendererTypes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>

namespace pg::renderer::detail
{
inline constexpr std::uint32_t kOverlayPixelBytes = 4;
inline constexpr auto kMaxOverlayBufferBytes = std::numeric_limits<std::uint32_t>::max();

struct CopyRect
{
    OverlayRect Region;
    std::uint32_t RowBytes{};
    std::uint32_t RowPitch{};
    std::uint32_t Offset{};
    std::uint32_t End{};

    [[nodiscard]] constexpr bool Covers(PixelSize size) const noexcept
    {
        return Region.X == 0 && Region.Y == 0 && Region.Width == size.Width && Region.Height == size.Height;
    }

    [[nodiscard]] constexpr std::uint32_t RowLength() const noexcept { return RowPitch / kOverlayPixelBytes; }
};

struct OverlayUploadAlignment
{
    std::uint32_t RowPitch;
    std::uint32_t Offset;
};

[[nodiscard]] constexpr std::optional<CopyRect>
PlanOverlayCopy(PixelSize size, OverlayRect region, std::uint64_t cursor, OverlayUploadAlignment alignment) noexcept
{
    if (region.Width == 0 || region.Height == 0 || region.X >= size.Width || region.Y >= size.Height ||
        region.Width > size.Width - region.X || region.Height > size.Height - region.Y ||
        cursor > kMaxOverlayBufferBytes || alignment.RowPitch == 0 || alignment.Offset == 0 ||
        alignment.RowPitch % kOverlayPixelBytes != 0 || alignment.Offset % kOverlayPixelBytes != 0)
    {
        return std::nullopt;
    }
    const auto alignUp = [](std::uint64_t bytes, std::uint32_t align) noexcept
    { return ((bytes + align - 1) / align) * align; };
    const auto rowBytes = static_cast<std::uint64_t>(region.Width) * kOverlayPixelBytes;
    const auto rowPitch = alignUp(rowBytes, alignment.RowPitch);
    const auto offset = alignUp(cursor, alignment.Offset);
    if (offset > kMaxOverlayBufferBytes || rowPitch > (kMaxOverlayBufferBytes - offset) / region.Height)
    {
        return std::nullopt;
    }
    return CopyRect{
        .Region = region,
        .RowBytes = static_cast<std::uint32_t>(rowBytes),
        .RowPitch = static_cast<std::uint32_t>(rowPitch),
        .Offset = static_cast<std::uint32_t>(offset),
        .End = static_cast<std::uint32_t>(offset + (rowPitch * region.Height)),
    };
}

[[nodiscard]] inline bool WriteOverlayCopy(std::span<std::byte> mapped, const CopyRect& copy, std::size_t sourcePitch,
                                           std::span<const std::byte> pixels) noexcept
{
    if (copy.End > mapped.size() || sourcePitch < copy.RowBytes || pixels.size() < copy.RowBytes ||
        copy.Region.Height - 1 > (pixels.size() - copy.RowBytes) / sourcePitch)
    {
        return false;
    }
    for (std::size_t row = 0; row < copy.Region.Height; ++row)
    {
        const auto source = pixels.subspan(row * sourcePitch, copy.RowBytes);
        const auto destination = mapped.subspan(copy.Offset + (row * copy.RowPitch), copy.RowBytes);
        std::memcpy(destination.data(), source.data(), copy.RowBytes);
    }
    return true;
}
} // namespace pg::renderer::detail
