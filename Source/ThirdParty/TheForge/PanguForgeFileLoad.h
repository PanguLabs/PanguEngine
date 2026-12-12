#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace pg::forge
{
// Forge v1.63 的 FSL 头与派生表按连续记录存放。
struct FslHeader
{
    std::array<char, 4> Magic;
    std::uint32_t VariantCount;
    std::array<std::uint32_t, 7> Metadata;
};

struct FslVariant
{
    std::uint64_t Hash;
    std::uint64_t Offset;
    std::uint64_t Size;
};

static_assert(sizeof(FslHeader) == 36 && sizeof(FslVariant) == 24);

template <typename Read>
[[nodiscard]] bool ValidateShaderVariants(std::uint64_t size, const FslHeader& header, std::uint64_t requiredVariant,
                                          const Read& read)
{
    constexpr std::array kMagic{'@', 'F', 'S', 'L'};
    // 固定加载器用 alloca 读取派生表；显式限制栈用量。FSL 每个非一致索引块均可再生成一个变体。
    constexpr std::size_t kMaximumVariantBytes = 4096;
    if (size < sizeof(header) || header.Magic != kMagic || header.VariantCount == 0 ||
        header.VariantCount > kMaximumVariantBytes / sizeof(FslVariant))
    {
        return false;
    }

    std::uint64_t nextPayload = sizeof(header) + (sizeof(FslVariant) * header.VariantCount);
    if (nextPayload > size)
    {
        return false;
    }
    bool found = header.VariantCount == 1;
    for (std::uint32_t index = 0; index < header.VariantCount; ++index)
    {
        FslVariant variant{};
        if (!read(variant) || variant.Offset != nextPayload || variant.Offset > size || variant.Size == 0 ||
            variant.Size > size - variant.Offset || variant.Size > std::numeric_limits<std::uint32_t>::max())
        {
            return false;
        }
        found |= variant.Hash == requiredVariant;
        nextPayload = variant.Offset + variant.Size;
    }
    return found && nextPayload == size;
}

[[nodiscard]] constexpr bool ValidTextureExtent(std::uint32_t width, std::uint32_t height,
                                                std::uint32_t deviceLimit) noexcept
{
    const auto limit = std::min<std::uint32_t>(deviceLimit, std::numeric_limits<std::uint16_t>::max());
    return width > 0 && width <= limit && height > 0 && height <= limit;
}

struct TextureUploadAlignment
{
    std::uint32_t Row;
    std::uint32_t Texture;
    std::uint32_t Upload;
};

// 固定 Forge 的单层 RGBA8 路径：逐行补齐，按子资源对齐，再按暂存缓冲的分配对齐补齐。
[[nodiscard]] constexpr std::optional<std::uint32_t> TextureUploadSize(std::uint32_t width, std::uint32_t height,
                                                                       TextureUploadAlignment alignment) noexcept
{
    constexpr std::uint64_t kLimit = std::numeric_limits<std::uint32_t>::max();
    constexpr std::uint64_t kPixelBytes = 4;
    const auto align = [](std::uint64_t bytes, std::uint64_t unit) { return ((bytes + unit - 1) / unit) * unit; };
    const auto rowAlignment = std::max(1U, alignment.Row);
    const auto rowPitch = align(std::uint64_t{width} * kPixelBytes, rowAlignment);
    const auto sliceAlignment = align(align(alignment.Texture, kPixelBytes), rowAlignment);
    if (rowPitch == 0 || rowPitch > kLimit || height == 0 || height > kLimit / rowPitch || sliceAlignment == 0 ||
        sliceAlignment > kLimit)
    {
        return std::nullopt;
    }
    const auto slicePitch = align(rowPitch * height, sliceAlignment);
    const auto size = align(slicePitch, std::max<std::uint64_t>(sliceAlignment, alignment.Upload));
    if (size > kLimit)
    {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(size);
}

} // namespace pg::forge
