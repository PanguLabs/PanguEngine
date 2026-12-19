#include "RenderAssetPayload.h"
#include "CookFiles.h"
#include "InputIndex.h"
#include "InputRecipe.h"
#include "MappingIdentity.h"
#include "PathEncoding.h"
#include "SceneCook.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build
{
namespace
{
// GeometryTF 使用宿主的小端字段。DDS 与本管线的 KTX 也使用小端字段。
std::uint32_t ReadWord(std::ifstream& input, std::uintmax_t offset)
{
    static_assert(std::endian::native == std::endian::little);
    std::array<char, sizeof(std::uint32_t)> bytes{};
    input.seekg(static_cast<std::streamoff>(offset));
    input.read(bytes.data(), bytes.size());
    return std::bit_cast<std::uint32_t>(bytes);
}

bool HasGeometryPayload(std::ifstream& input, std::uintmax_t size)
{
    constexpr std::size_t kMagicSize = std::string_view("GeometryTF").size();
    std::uintmax_t offset = kMagicSize;
    // 默认 -pgltf 的 Geometry、GeometryData 和 shadow 数据都以独立的 uint32 长度开头。
    constexpr int kBlockCount = 3;
    for (int block = 0; block < kBlockCount; ++block)
    {
        if (offset > size || size - offset < sizeof(std::uint32_t))
        {
            return false;
        }
        const auto length = ReadWord(input, offset);
        offset += sizeof(std::uint32_t);
        if (!input || length == 0 || length > size - offset)
        {
            return false;
        }
        offset += length;
    }
    return offset == size;
}

bool HasRgbaPayload(std::uintmax_t actualBytes, std::uint32_t width, std::uint32_t height)
{
    constexpr std::uint32_t kPixelBytes = 4;
    return width != 0 && height != 0 && actualBytes % kPixelBytes == 0 &&
           actualBytes / kPixelBytes == static_cast<std::uint64_t>(width) * height;
}

bool HasDdsPayload(std::ifstream& input, std::uintmax_t size)
{
    // -pt --out-dds 的基本色 PNG 固定生成单层 RGBA8 sRGB 和 DX10 扩展头。
    constexpr std::uint32_t kHeaderSize = 124;
    constexpr std::uint32_t kDx10FourCc = 0x30315844;
    constexpr std::uint32_t kRgba8Srgb = 29;
    constexpr std::uint32_t kPayloadOffset = 4 + kHeaderSize + 20;
    if (size < kPayloadOffset || ReadWord(input, 4) != kHeaderSize || ReadWord(input, 84) != kDx10FourCc ||
        ReadWord(input, 128) != kRgba8Srgb || ReadWord(input, 28) != 1)
    {
        return false;
    }
    const auto height = ReadWord(input, 12);
    const auto width = ReadWord(input, 16);
    return input && HasRgbaPayload(size - kPayloadOffset, width, height);
}

bool HasKtxPayload(std::ifstream& input, std::uintmax_t size)
{
    constexpr std::uint32_t kHeaderSize = 64;
    constexpr std::uint32_t kLittleEndian = 0x04030201;
    constexpr std::uint32_t kSrgb8Alpha8 = 0x8C43;
    if (size < kHeaderSize || ReadWord(input, 12) != kLittleEndian || ReadWord(input, 28) != kSrgb8Alpha8 ||
        ReadWord(input, 52) != 1 || ReadWord(input, 56) != 1)
    {
        return false;
    }
    const auto width = ReadWord(input, 36);
    // TinyKTX 将一行纹理编码为 1D，pixelHeight 字段为零。
    const auto height = std::max(1U, ReadWord(input, 40));
    const std::uintmax_t mipOffset = kHeaderSize + static_cast<std::uintmax_t>(ReadWord(input, 60));
    if (mipOffset > size || size - mipOffset < sizeof(std::uint32_t))
    {
        return false;
    }
    const auto mipBytes = ReadWord(input, mipOffset);
    return input && mipBytes == size - mipOffset - sizeof(std::uint32_t) && HasRgbaPayload(mipBytes, width, height);
}
bool HasInputPayload(const std::filesystem::path& candidate, std::string_view kind,
                     const std::filesystem::path& outputs)
{
    using namespace input::content;
    constexpr auto kLimit = std::numeric_limits<std::streamsize>::max();
    const auto file = cook::ReadBoundedFile(candidate, kLimit);
    if (!file)
    {
        return false;
    }
    if (kind == "input")
    {
        const auto name = plugin::PathToUtf8(candidate.filename());
        const auto id = ParseMappingId(std::string_view(name).substr(0, 32));
        return id && RecipeMember(*id) == "Input/" + name && DecodeRecipe(*id, std::as_bytes(std::span(*file)));
    }
    const auto index = DecodeInputIndex(*file);
    if (!index)
    {
        return false;
    }
    std::set<std::string> expected;
    std::ifstream claims(outputs);
    for (std::string member; std::getline(claims, member);)
    {
        if (member.starts_with("Input/"))
        {
            expected.insert(std::move(member));
        }
    }
    if (!claims.eof() || expected.erase("Input/index.json") != 1)
    {
        return false;
    }
    const auto compiledRoot = candidate.parent_path().parent_path();
    for (const auto& entry : index->Entries)
    {
        if (expected.erase(entry.Path) != 1)
        {
            return false;
        }
        const auto recipe = cook::ReadBoundedFile(compiledRoot / entry.Path, kLimit);
        if (!recipe || RecipeDigest(std::as_bytes(std::span(*recipe))) != entry.Digest)
        {
            return false;
        }
    }
    return expected.empty();
}
} // namespace

bool HasCompleteRenderAssetPayload(const std::filesystem::path& candidate, std::string_view kind,
                                   const std::filesystem::path& outputs)
{
    if (kind == "input" || kind == "input-index")
    {
        return HasInputPayload(candidate, kind, outputs);
    }
    if (kind == "scene")
    {
        return HasValidSceneRecipe(candidate);
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(candidate, error);
    std::ifstream input(candidate, std::ios::binary);
    if (error || !input)
    {
        return false;
    }
    if (kind == "mesh")
    {
        return HasGeometryPayload(input, size);
    }
    if (kind == "dds")
    {
        return HasDdsPayload(input, size);
    }
    return kind == "ktx" && HasKtxPayload(input, size);
}
} // namespace pg::build
