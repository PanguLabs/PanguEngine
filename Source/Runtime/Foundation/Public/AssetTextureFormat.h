#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace pg::asset::format
{
[[nodiscard]] inline std::uint32_t UInt32(std::span<const std::byte> data, std::size_t offset, bool bigEndian = false)
{
    std::uint32_t value{};
    unsigned index{};
    for (const auto byte : data.subspan(offset, 4))
    {
        value |= std::to_integer<std::uint32_t>(byte) << (8U * (bigEndian ? 3U - index : index));
        ++index;
    }
    return value;
}

[[nodiscard]] inline bool Match(std::span<const std::byte> data, std::string_view signature)
{
    return data.size() >= signature.size() &&
           std::ranges::equal(data.first(signature.size()), std::as_bytes(std::span{signature}));
}

[[nodiscard]] inline bool CheckTexture(std::span<const std::byte> data, std::string_view format, std::uint32_t width,
                                       std::uint32_t height)
{
    if (width == 0 || height == 0 || std::uint64_t{width} * height > data.size() / 4U)
    {
        return false;
    }
    // 当前 Forge 命令生成单层 RGBA8 sRGB 纹理，无 mip 链。
    const auto payload = std::uint64_t{width} * height * 4U;
    if (format == "ktx")
    {
        constexpr std::size_t kHeader = 64;
        // TinyKTX 为 sRGB 数据使用 GL_SRGB_ALPHA 作为格式字段。
        constexpr std::uint32_t kSrgbAlpha = 0x8C42;
        constexpr std::uint32_t kSrgb8Alpha8 = 0x8C43;
        return data.size() >= kHeader + 4U && Match(data, "\xabKTX 11\xbb\r\n\x1a\n") &&
               UInt32(data, 12) == 0x04030201 && UInt32(data, 16) == 0x1401 && UInt32(data, 20) == 1 &&
               UInt32(data, 24) == kSrgbAlpha && UInt32(data, 28) == kSrgb8Alpha8 && UInt32(data, 32) == kSrgbAlpha &&
               UInt32(data, 36) == width && UInt32(data, 40) == (height == 1U ? 0U : height) && UInt32(data, 44) == 0 &&
               UInt32(data, 48) == 0 && UInt32(data, 52) == 1 && UInt32(data, 56) == 1 && UInt32(data, 60) == 0 &&
               UInt32(data, kHeader) == payload && data.size() == kHeader + 4U + payload;
    }
    constexpr std::size_t kDx10Header = 148;
    constexpr std::uint32_t kRgba8Srgb = 29;
    // TinyDDS 固定写入 CAPS、PIXELFORMAT、MIPMAPCOUNT；二维写 HEIGHT，单行写 WIDTH。
    constexpr std::uint32_t kBaseFlags = 0x00021001;
    constexpr std::uint32_t kHeightFlag = 0x00000002;
    constexpr std::uint32_t kWidthFlag = 0x00000004;
    constexpr std::uint32_t kTextureCaps = 0x00401008;
    const auto singleRowFlag = width > 1U ? kWidthFlag : 0U;
    const auto flags = kBaseFlags | (height > 1U ? kHeightFlag : singleRowFlag);
    const auto singleRowDimension = width > 1U ? 2U : 0U;
    const auto resourceDimension = height > 1U ? 3U : singleRowDimension;
    return format == "dds" && data.size() == kDx10Header + payload && Match(data, "DDS ") && UInt32(data, 4) == 124 &&
           UInt32(data, 8) == flags && UInt32(data, 12) == height && UInt32(data, 16) == width &&
           UInt32(data, 20) == 0 && UInt32(data, 24) == 0 && UInt32(data, 28) == 1 && UInt32(data, 76) == 32 &&
           UInt32(data, 80) == 4 && Match(data.subspan(84), "DX10") &&
           std::ranges::all_of(data.subspan(88, 20), [](std::byte byte) { return byte == std::byte{}; }) &&
           UInt32(data, 108) == kTextureCaps && UInt32(data, 112) == 0 && UInt32(data, 116) == 0 &&
           UInt32(data, 120) == 0 && UInt32(data, 128) == kRgba8Srgb && UInt32(data, 132) == resourceDimension &&
           UInt32(data, 136) == 0 && UInt32(data, 140) == 0 && UInt32(data, 144) == 0;
}
} // namespace pg::asset::format
