#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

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

inline constexpr std::uint64_t kMaxMaterialBytes = 256;
[[nodiscard]] constexpr std::optional<std::uint64_t> SceneLimit(std::uint64_t body, std::uint64_t dependencies)
{
    constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
    if (body > kMax - 128 || dependencies > (kMax - 128 - body) / 128)
    {
        return {};
    }
    return body + 128 + (128 * dependencies);
}

using Wire = std::span<const std::byte>;
[[nodiscard]] inline std::string IdText(const std::array<std::byte, 16>& bytes)
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text;
    text.reserve(32);
    for (const auto byte : bytes)
    {
        text += kDigits.at(std::to_integer<unsigned>(byte) >> 4U);
        text += kDigits.at(std::to_integer<unsigned>(byte) & 15U);
    }
    return text;
}
struct Resource
{
    std::string_view Asset;
    std::uint32_t SubId{};
    std::string_view Kind;
    bool Soft{};
    bool External{};
};

// v1 封套只允许确定长度的四元组与六列资源行。按字段消费，视图借用至原始块释放。
[[nodiscard]] inline std::optional<std::uint64_t> Argument(Wire& bytes, unsigned major)
{
    if (bytes.empty())
    {
        return {};
    }
    const auto header = std::to_integer<unsigned>(bytes.front());
    bytes = bytes.subspan(1);
    if ((header >> 5U) != major)
    {
        return {};
    }
    return ReadCborArgument(header & 31U, bytes);
}

[[nodiscard]] inline std::optional<std::string_view> Text(Wire& bytes)
{
    const auto count = Argument(bytes, 3);
    if (!count || *count > bytes.size())
    {
        return {};
    }
    // 字符视图只读借用 CBOR 文本，保留内嵌零。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), static_cast<std::size_t>(*count)};
    bytes = bytes.subspan(text.size());
    return text;
}

[[nodiscard]] inline std::optional<Resource> ReadResource(Wire& bytes)
{
    if (Argument(bytes, 4) != 6U)
    {
        return {};
    }
    const auto asset = Text(bytes);
    const auto sub = Argument(bytes, 0);
    const auto kind = Argument(bytes, 0);
    const auto load = Argument(bytes, 0);
    const auto location = Argument(bytes, 0);
    if (!asset || asset->size() != 32 || asset->find_first_not_of("0123456789abcdef") != std::string_view::npos ||
        !sub || !std::in_range<std::uint32_t>(*sub) || !kind || !std::in_range<std::uint8_t>(*kind) || !load ||
        *load > 1 || !location || *location > 1 || Argument(bytes, 0) != 0U)
    {
        return {};
    }
    std::string_view name;
    switch (static_cast<ResourceKind>(*kind))
    {
    case ResourceKind::kMaterial:
        name = "Material";
        break;
    case ResourceKind::kMesh:
        name = "Mesh";
        break;
    case ResourceKind::kTexture:
        name = "Texture";
        break;
    default:
        return {};
    }
    return Resource{
        .Asset = *asset,
        .SubId = static_cast<std::uint32_t>(*sub),
        .Kind = name,
        .Soft = *load == 1,
        .External = *location == 1,
    };
}

[[nodiscard]] inline bool Header(Wire& bytes, std::string_view magic)
{
    return Argument(bytes, 4) == 4U && Text(bytes) == magic && Argument(bytes, 0) == kVersion;
}

[[nodiscard]] inline std::optional<Resource> ReadMaterial(Wire bytes, std::string_view identity)
{
    if (bytes.size() > kMaxMaterialBytes || !Header(bytes, kMaterialMagic) || Text(bytes) != identity)
    {
        return {};
    }
    const auto texture = ReadResource(bytes);
    if (!texture || texture->Kind != "Texture" || !bytes.empty())
    {
        return {};
    }
    return texture;
}

[[nodiscard]] inline std::optional<std::string_view> ReadScene(Wire& bytes, std::uint64_t maxBody,
                                                               std::size_t dependencies)
{
    const auto limit = SceneLimit(maxBody, dependencies);
    if (!limit || bytes.size() > *limit || !Header(bytes, kSceneMagic))
    {
        return {};
    }
    const auto body = Text(bytes);
    if (!body || body->size() > maxBody || Argument(bytes, 4) != dependencies)
    {
        return {};
    }
    return body;
}
} // namespace pg::deployment::recipe
