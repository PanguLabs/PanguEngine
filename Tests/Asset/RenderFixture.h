#pragma once
#include "AssetFixture.h"
#include <AssetIdentityTypes.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace pg::asset::test
{
inline constexpr std::string_view kScene = "03000000000000000000000000000000";
inline constexpr std::string_view kMesh = "04000000000000000000000000000000";
inline constexpr std::string_view kMaterial = "05000000000000000000000000000000";
inline constexpr std::string_view kTexture = "06000000000000000000000000000000";

inline ProductId Id(unsigned byte) { return {.Asset = {.Bytes = {static_cast<std::byte>(byte)}}}; }

inline std::string Cbor(const Json& value)
{
    const auto bytes = Json::to_cbor(value);
    return {bytes.begin(), bytes.end()};
}

inline Json Edge(std::string_view id, std::string_view kind, bool hard)
{
    return {
        {"asset", id},         {"subId", 0},         {"kind", kind}, {"load", hard ? "Hard" : "Soft"},
        {"location", "Local"}, {"scope", "Runtime"},
    };
}

inline void Word(std::string& bytes, std::size_t offset, std::uint32_t value)
{
    std::memcpy(&bytes.at(offset), &value, sizeof(value));
}

// v1.63 的静态三角形，Geometry、GeometryData、Shadow 三段，位置和 UV 紧跟三个 16 位索引。
inline std::string Triangle()
{
    std::string bytes("GeometryTF");
    bytes.resize(852);
    Word(bytes, 10, 384);
    Word(bytes, 210, 0x500);
    Word(bytes, 214, 3);
    Word(bytes, 218, 3);
    Word(bytes, 366, 3);
    Word(bytes, 370, 1);
    Word(bytes, 398, 80);
    Word(bytes, 482, 366);
    Word(bytes, 650, 12);
    Word(bytes, 682, 4);
    Word(bytes, 726, 3);
    Word(bytes, 758, 3);
    bytes.at(800) = 1;
    bytes.at(802) = 2;
    Word(bytes, 816, 0x3f800000);
    Word(bytes, 832, 0x3f800000);
    return bytes;
}

inline std::string Dds()
{
    std::string bytes{"DDS "};
    bytes.resize(152);
    Word(bytes, 4, 124);
    Word(bytes, 8, 0x21001);
    Word(bytes, 12, 1);
    Word(bytes, 16, 1);
    Word(bytes, 28, 1);
    Word(bytes, 76, 32);
    Word(bytes, 80, 4);
    bytes.replace(84, 4, "DX10");
    Word(bytes, 108, 0x401008);
    Word(bytes, 128, 29);
    return bytes;
}

} // namespace pg::asset::test
