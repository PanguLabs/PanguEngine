#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace pg::deployment::recipe
{
inline constexpr std::string_view kSceneMagic = "PGSCENE";
inline constexpr std::string_view kMaterialMagic = "PGMATERIAL";
inline constexpr unsigned kVersion = 1;

enum class ResourceKind : std::uint8_t
{
    kMaterial = 4,
    kMesh = 6,
    kTexture = 7,
};

// CBOR 第 5 位以下记录参数或其字节宽度，v1 只接受最短的定长表达。
[[nodiscard]] inline std::optional<std::uint64_t> ReadCborArgument(unsigned info, std::span<const std::byte>& bytes)
{
    constexpr unsigned kFirstExtended = 24;
    constexpr unsigned kLastExtended = 27;
    if (info < kFirstExtended)
    {
        return info;
    }
    if (info > kLastExtended)
    {
        return std::nullopt;
    }
    const std::size_t width = std::size_t{1} << (info - kFirstExtended);
    if (width > bytes.size())
    {
        return std::nullopt;
    }
    std::uint64_t value{};
    for (const auto byte : bytes.first(width))
    {
        value = (value << 8U) | std::to_integer<unsigned>(byte);
    }
    bytes = bytes.subspan(width);
    constexpr std::array<std::uint64_t, 4> kMinimum{24, 256, 65536, 4294967296};
    return value >= kMinimum.at(info - kFirstExtended) ? std::optional(value) : std::nullopt;
}

[[nodiscard]] inline bool HasRecipeEnvelope(std::span<const std::byte> bytes, std::size_t maxDepth)
{
    constexpr unsigned kNull = 0xf6;
    constexpr unsigned kUnsigned = 0;
    constexpr unsigned kText = 3;
    constexpr unsigned kArray = 4;
    constexpr unsigned kMajorShift = 5;
    constexpr unsigned kArgumentMask = 31;
    // 外层文档占一槽，场景封套及资源表和每行各占一槽。
    std::array<std::uint64_t, 4> remaining{1};
    std::size_t depth = 1;
    while (depth != 0U)
    {
        auto& count = remaining.at(depth - 1U);
        if (count == 0U)
        {
            --depth;
            continue;
        }
        if (bytes.empty())
        {
            return false;
        }
        --count;
        const auto header = std::to_integer<unsigned>(bytes.front());
        bytes = bytes.subspan(1);
        if (header == kNull)
        {
            continue;
        }
        const auto major = header >> kMajorShift;
        const auto argument = ReadCborArgument(header & kArgumentMask, bytes);
        if (!argument)
        {
            return false;
        }
        if (major == kUnsigned)
        {
            continue;
        }
        if (*argument > bytes.size())
        {
            return false;
        }
        if (major == kText)
        {
            bytes = bytes.subspan(static_cast<std::size_t>(*argument));
            continue;
        }
        if (major != kArray || depth > maxDepth || depth == remaining.size())
        {
            return false;
        }
        remaining.at(depth++) = *argument;
    }
    return bytes.empty();
}
} // namespace pg::deployment::recipe
