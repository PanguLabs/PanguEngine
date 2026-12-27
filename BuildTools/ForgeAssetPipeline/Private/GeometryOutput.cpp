#include "GeometryOutput.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <istream>
#include <limits>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>

#include <IGraphics.h>
#include <IResourceLoader.h>

namespace pg::build
{
namespace
{
using Shadow = GeometryData::ShadowData;
using Draw = IndirectDrawIndexArguments;
static_assert(std::endian::native == std::endian::little && sizeof(void*) == 8);
static_assert(sizeof(Geometry) == 352 && sizeof(GeometryData) == 80 && sizeof(Shadow) == 312 && sizeof(Draw) == 20);

template <typename T>
bool Read(std::istream& input, T& value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    std::array<char, sizeof(T)> bytes{};
    if (!input.read(bytes.data(), sizeof(T)))
    {
        return false;
    }
    std::memcpy(&value, bytes.data(), sizeof(T));
    return true;
}

bool ReadDraws(std::istream& input, Geometry& geometry)
{
    std::uint32_t size{};
    if (!Read(input, size) || !Read(input, geometry) || geometry.mDrawArgCount == 0 || geometry.mVertexCount == 0)
    {
        return false;
    }

    // v1.63 静态网格由 calloc 创建，未使用的 GPU 绑定、Meshlet 和保留字段必须为空。
    const bool wide = geometry.mVertexCount > std::numeric_limits<std::uint16_t>::max();
    const auto drawBytes = geometry.mDrawArgCount * sizeof(Draw);
    const auto paddedBytes = (drawBytes + 15U) & ~std::size_t{15U};
    const auto bytes = std::as_bytes(std::span{&geometry, 1});
    const auto empty = [](std::byte byte) { return byte == std::byte{}; };
    if (size != sizeof(Geometry) + paddedBytes || geometry.pDrawArgs != nullptr ||
        geometry.mIndexType != (wide ? INDEX_TYPE_UINT32 : INDEX_TYPE_UINT16) || geometry.mVertexBufferCount != 0 ||
        !std::ranges::all_of(bytes.first<offsetof(Geometry, pDrawArgs)>(), empty) ||
        !std::ranges::all_of(geometry.mVertexStrides, [](auto stride) { return stride == 0; }) ||
        !std::ranges::all_of(bytes.subspan<offsetof(Geometry, pGeometryBuffer)>(), empty))
    {
        return false;
    }

    std::uint32_t first{};
    for (std::uint32_t i = 0; i < geometry.mDrawArgCount; ++i)
    {
        Draw draw{};
        if (!Read(input, draw) || draw.mInstanceCount != 1 || draw.mStartInstance != 0 || draw.mVertexOffset != 0 ||
            draw.mStartIndex != first || draw.mIndexCount == 0 || draw.mIndexCount % 3 != 0 ||
            draw.mIndexCount > geometry.mIndexCount - first)
        {
            return false;
        }
        first += draw.mIndexCount;
    }
    input.seekg(static_cast<std::streamoff>(paddedBytes - drawBytes), std::ios::cur);
    return input && first == geometry.mIndexCount;
}

template <typename Index>
bool ReadIndices(std::istream& input, const Geometry& geometry)
{
    // 绘制参数已限定顶点偏移为零，所有索引直接引用同一个顶点区。
    std::array<Index, 4096> buffer{};
    std::array<char, sizeof(buffer)> bytes{};
    std::size_t remaining = geometry.mIndexCount;
    while (remaining != 0)
    {
        const auto chunk = std::span{buffer}.first(std::min(remaining, buffer.size()));
        if (!input.read(bytes.data(), static_cast<std::streamsize>(chunk.size_bytes())))
        {
            return false;
        }
        std::memcpy(chunk.data(), bytes.data(), chunk.size_bytes());
        if (std::ranges::any_of(chunk, [&](Index index) { return index >= geometry.mVertexCount; }))
        {
            return false;
        }
        remaining -= chunk.size();
    }
    return true;
}

bool ValidShadow(const Geometry& geometry, const Shadow& shadow, std::uint32_t size)
{
    // 读取器重建的指针不得携带转换进程的地址。
    if (shadow.pIndices != nullptr ||
        std::ranges::any_of(shadow.pAttributes, [](const void* attribute) { return attribute != nullptr; }))
    {
        return false;
    }
    const auto indexStride = geometry.mIndexType == INDEX_TYPE_UINT16 ? sizeof(std::uint16_t) : sizeof(std::uint32_t);
    std::uint64_t bytes = sizeof(Shadow) + (indexStride * geometry.mIndexCount);
    constexpr auto kStrides = []
    {
        std::array<std::uint32_t, MAX_SEMANTICS> strides{};
        strides.at(SEMANTIC_POSITION) = 12;
        strides.at(SEMANTIC_TEXCOORD0) = 4;
        return strides;
    }();
    for (const auto [stride, actual, count] : std::views::zip(kStrides, shadow.mVertexStrides, shadow.mAttributeCount))
    {
        if (actual != stride || count != (stride == 0 ? 0U : geometry.mVertexCount))
        {
            return false;
        }
        bytes += std::uint64_t{stride} * geometry.mVertexCount;
    }
    return size == bytes;
}
} // namespace

std::expected<void, GeometryValidationError> ValidateGeometry(const std::filesystem::path& candidate)
{
    std::ifstream file(candidate, std::ios::binary);
    const auto invalid = [&](std::string_view reason)
    { return std::unexpected(GeometryValidationError{.Reason = reason, .ReadFailed = file.bad()}); };
    if (!file)
    {
        return std::unexpected(GeometryValidationError{.Reason = "Cannot open GeometryTF", .ReadFailed = true});
    }
    std::array<char, sizeof(GEOMETRY_FILE_MAGIC_STR)> magic{};
    Geometry geometry{};
    if (!Read(file, magic) || !std::ranges::equal(magic, GEOMETRY_FILE_MAGIC_STR) || !ReadDraws(file, geometry))
    {
        return invalid("Geometry");
    }

    // 本管线不输出骨骼、毛发或用户数据。固定版本的空 GeometryData 全为零。
    std::uint32_t dataSize{};
    std::array<char, sizeof(GeometryData)> data{};
    if (!Read(file, dataSize) || dataSize != data.size() || !Read(file, data) ||
        !std::ranges::all_of(data, [](char byte) { return byte == 0; }))
    {
        return invalid("GeometryData");
    }

    std::uint32_t shadowSize{};
    Shadow shadow{};
    if (!Read(file, shadowSize))
    {
        return invalid("ShadowData size");
    }
    const auto shadowStart = file.tellg();
    if (!Read(file, shadow) || !ValidShadow(geometry, shadow, shadowSize))
    {
        return invalid("ShadowData");
    }
    const auto shadowEnd = file.seekg(0, std::ios::end).tellg();
    if (shadowStart < 0 || shadowEnd < 0)
    {
        return std::unexpected(GeometryValidationError{.Reason = "Cannot seek GeometryTF", .ReadFailed = true});
    }
    if (shadowEnd - shadowStart != shadowSize)
    {
        return invalid("ShadowData");
    }

    if (!file.seekg(shadowStart + static_cast<std::streamoff>(sizeof(Shadow))))
    {
        return std::unexpected(GeometryValidationError{.Reason = "Cannot seek GeometryTF indices", .ReadFailed = true});
    }
    const bool validIndices = geometry.mIndexType == INDEX_TYPE_UINT16 ? ReadIndices<std::uint16_t>(file, geometry)
                                                                       : ReadIndices<std::uint32_t>(file, geometry);
    if (!validIndices)
    {
        return invalid("ShadowData indices");
    }

    return {};
}
} // namespace pg::build
