#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <variant>

namespace pg::asset
{
struct AssetId
{
    std::array<std::byte, 16> Bytes{};
    auto operator<=>(const AssetId&) const = default;
};

struct ProductId
{
    AssetId Asset;
    std::uint32_t SubId{};
    auto operator<=>(const ProductId&) const = default;
};

struct Package
{
    auto operator<=>(const Package&) const = default;
};

enum class ChunkKind : std::uint8_t
{
    kMain,
    kInputIndex,
};

struct ChunkId
{
    std::variant<ProductId, Package> Owner;
    ChunkKind Kind{};
    std::uint32_t Ordinal{};
    auto operator<=>(const ChunkId&) const = default;
};
} // namespace pg::asset
