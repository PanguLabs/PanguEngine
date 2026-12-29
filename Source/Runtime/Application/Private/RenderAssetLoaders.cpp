#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetLoader.h>
#include <AssetRecipeEnvelope.h>
#include <AssetSource.h>
#include <AssetTextureFormat.h>
#include <CpuAssetLoader.h>
#include <ModuleDeclaration.h>
#include <RegistrationContext.h>
#include <RenderAssets.h>
#include <Result.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <string_view>

namespace pg::app
{
namespace
{
using namespace asset;
using asset::format::UInt32;
namespace recipe = deployment::recipe;
constexpr auto kInvalid = MakeAssetError(AssetError::kInvalidSource);

struct MaterialCodec
{
    [[nodiscard]] static Result<Footprint> Estimate(const ProductInfo& product)
    {
        if (product.Encoding != "material-recipe" || product.BlockSize > recipe::kMaxMaterialBytes ||
            product.Dependencies.size() != 1 || product.Dependencies.front().Kind != AssetType<TextureAsset>::kKind)
        {
            return std::unexpected(kInvalid);
        }
        return Footprint{
            .ResidentBytes = sizeof(MaterialAsset),
            .ScratchBytes = sizeof(MaterialAsset) + recipe::kMaxMaterialBytes,
        };
    }
    [[nodiscard]] static Result<MaterialAsset> Read(const DecodeInput& input)
    {
        const auto& product = input.Product();
        const auto& edge = product.Dependencies.front();
        const auto texture = recipe::ReadMaterial(input.Block().View(), recipe::IdText(product.Id.Asset.Bytes));
        if (!texture || texture->Asset != recipe::IdText(edge.Id.Asset.Bytes) || texture->SubId != edge.Id.SubId ||
            texture->Soft != (edge.Load == LoadPolicy::kSoft) ||
            texture->External != (edge.Location == LocationPolicy::kExternal) || edge.Scope != ReferenceScope::kRuntime)
        {
            return std::unexpected(MakeAssetError(AssetError::kUndeclaredDependency));
        }
        return MaterialAsset{edge};
    }
    static std::uint64_t Size(const MaterialAsset& /*value*/) { return sizeof(MaterialAsset); }
    [[nodiscard]] static Status Bind(MaterialAsset& value, DependencyView children)
    {
        if (value.Load == LoadPolicy::kSoft && children.empty())
        {
            return {};
        }
        if (value.Load != LoadPolicy::kHard || children.size() != 1 ||
            children.front().Id != value.BaseColor.GetProductId())
        {
            return std::unexpected(MakeAssetError(AssetError::kUndeclaredDependency));
        }
        value.BoundTexture = children.front().Payload.get().Get<TextureAsset>();
        if (value.BoundTexture == nullptr)
        {
            return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
        }
        return {};
    }
};

template <class T>
struct BinaryCodec
{
    [[nodiscard]] static Result<Footprint> Estimate(const ProductInfo& product)
    {
        if (!product.Dependencies.empty() || product.BlockSize > std::numeric_limits<std::uint32_t>::max())
        {
            return std::unexpected(kInvalid);
        }
        return Footprint{.ResidentBytes = sizeof(T) + product.BlockSize, .ScratchBytes = sizeof(T)};
    }
    static std::uint64_t Size(const T& value) { return sizeof(T) + value.Storage.capacity(); }
};

struct TextureCodec : BinaryCodec<TextureAsset>
{
    [[nodiscard]] static Result<TextureAsset> Read(const DecodeInput& input)
    {
        const auto bytes = input.Block().View();
        const auto& encoding = input.Product().Encoding;
        const bool dds = encoding == "dds";
        const auto offset = dds ? 148U : 68U;
        if (bytes.size() < offset)
        {
            return std::unexpected(kInvalid);
        }
        const auto width = UInt32(bytes, dds ? 16U : 36U);
        const auto height = dds ? UInt32(bytes, 12) : std::max(1U, UInt32(bytes, 40));
        if (!asset::format::CheckTexture(bytes, encoding, width, height))
        {
            return std::unexpected(kInvalid);
        }
        const auto pixels = bytes.subspan(offset);
        return TextureAsset{.Storage = {pixels.begin(), pixels.end()}, .Width = width, .Height = height};
    }
};

bool Zero(ByteView bytes)
{
    return std::ranges::all_of(bytes, [](std::byte value) { return value == std::byte{}; });
}

bool TakeSection(ByteView& bytes, ByteView& section)
{
    if (bytes.size() < 4U)
    {
        return false;
    }
    const auto size = UInt32(bytes, 0);
    bytes = bytes.subspan(4);
    if (size > bytes.size())
    {
        return false;
    }
    section = bytes.first(size);
    bytes = bytes.subspan(size);
    return true;
}

// GeometryTF v1.63 的固定 64 位小端线格式。逐字节检查 Cook 的空指针槽，绝不解释序列化地址。
bool Draws(ByteView geometry, MeshAsset& mesh)
{
    constexpr unsigned kHeader = 352;
    if (geometry.size() < kHeader || !Zero(geometry.first(196)) || !Zero(geometry.subspan(208, kHeader - 208)))
    {
        return false;
    }
    const auto layout = UInt32(geometry, 196);
    mesh.DrawCount = layout >> 10U;
    mesh.IndexCount = UInt32(geometry, 200);
    mesh.VertexCount = UInt32(geometry, 204);
    mesh.IndexStride = mesh.VertexCount > std::numeric_limits<std::uint16_t>::max() ? 4U : 2U;
    if (mesh.VertexCount == 0 || mesh.DrawCount == 0 || mesh.DrawCount > 256 || mesh.IndexCount > 0x3fffffffU ||
        (layout & 1023U) != (mesh.IndexStride == 2U ? 256U : 0U) ||
        geometry.size() != kHeader + (((mesh.DrawCount * 20U) + 15U) & ~15U))
    {
        return false;
    }
    std::uint32_t first{};
    for (std::size_t i = 0; i < mesh.DrawCount; ++i)
    {
        const auto draw = geometry.subspan(kHeader + (i * 20U), 20);
        const auto count = UInt32(draw, 0);
        if (count == 0 || count % 3U != 0 || count > mesh.IndexCount - first || count / 3U > (1U << 22U) ||
            UInt32(draw, 4) != 1 || UInt32(draw, 8) != first || !Zero(draw.last(8)))
        {
            return false;
        }
        first += count;
    }
    return first == mesh.IndexCount;
}

std::uint32_t HalfWord(ByteView bytes, std::size_t offset)
{
    const auto pair = bytes.subspan(offset, 2);
    return std::to_integer<unsigned>(pair.front()) | (std::to_integer<unsigned>(pair.back()) << 8U);
}

bool Shadow(ByteView bytes, const MeshAsset& mesh)
{
    constexpr unsigned kHeader = 312;
    const auto indexBytes = std::uint64_t{mesh.IndexCount} * mesh.IndexStride;
    if (bytes.size() != kHeader + indexBytes + (std::uint64_t{mesh.VertexCount} * 16U) || !Zero(bytes.first(160)))
    {
        return false;
    }
    // 19 个语义，1 对应 float3 位置，9 对应 half2 UV。
    for (std::size_t i = 0; i < 19; ++i)
    {
        const unsigned uv = i == 9 ? 4U : 0U;
        const unsigned stride = i == 1 ? 12U : uv;
        if (UInt32(bytes, 160 + (i * 4)) != stride ||
            UInt32(bytes, 236 + (i * 4)) != (stride == 0 ? 0U : mesh.VertexCount))
        {
            return false;
        }
    }
    bytes = bytes.subspan(kHeader);
    for (std::size_t offset = 0; offset < indexBytes; offset += mesh.IndexStride)
    {
        const auto index = mesh.IndexStride == 2U ? HalfWord(bytes, offset) : UInt32(bytes, offset);
        if (index >= mesh.VertexCount)
        {
            return false;
        }
    }
    bytes = bytes.subspan(indexBytes);
    const auto positions = std::size_t{mesh.VertexCount} * 12U;
    for (std::size_t offset = 0; offset < positions; offset += 4)
    {
        if (!std::isfinite(std::bit_cast<float>(UInt32(bytes, offset))))
        {
            return false;
        }
    }
    for (std::size_t offset = positions; offset < bytes.size(); offset += 2)
    {
        if ((HalfWord(bytes, offset) & 0x7c00U) == 0x7c00U)
        {
            return false;
        }
    }
    return true;
}

struct MeshCodec : BinaryCodec<MeshAsset>
{
    [[nodiscard]] static Result<MeshAsset> Read(const DecodeInput& input)
    {
        constexpr std::string_view kMagic = "GeometryTF";
        auto bytes = input.Block().View();
        if (input.Product().Encoding != "geometry-tf" || !asset::format::Match(bytes, kMagic))
        {
            return std::unexpected(kInvalid);
        }
        bytes = bytes.subspan(kMagic.size());
        ByteView geometry;
        ByteView data;
        ByteView shadow;
        MeshAsset mesh;
        if (!TakeSection(bytes, geometry) || !TakeSection(bytes, data) || !TakeSection(bytes, shadow) ||
            !bytes.empty() || !Draws(geometry, mesh) || data.size() != 80U || !Zero(data) || !Shadow(shadow, mesh))
        {
            return std::unexpected(kInvalid);
        }
        const auto draws = geometry.subspan(352, std::size_t{mesh.DrawCount} * 20U);
        const auto vertices = shadow.subspan(312);
        mesh.Storage.reserve(draws.size() + vertices.size());
        mesh.Storage.append_range(draws);
        mesh.Storage.append_range(vertices);
        return mesh;
    }
};
} // namespace

Status RegisterRenderLoaders(module::RegistrationContext& context) noexcept
{
    constexpr auto kFactory = [](unsigned id)
    { return module::DeclarationId{.Bytes = {std::byte{0xdb}, std::byte{0x43}, static_cast<std::byte>(id)}}; };
    if (auto status = asset::DeclareCpuLoader<MaterialAsset, MaterialCodec>(context, kFactory(3), "material-recipe");
        !status)
    {
        return status;
    }
    if (auto status = asset::DeclareCpuLoader<MeshAsset, MeshCodec>(context, kFactory(4), "geometry-tf"); !status)
    {
        return status;
    }
    if (auto status = asset::DeclareCpuLoader<TextureAsset, TextureCodec>(context, kFactory(5), "dds"); !status)
    {
        return status;
    }
    return asset::DeclareCpuLoader<TextureAsset, TextureCodec>(context, kFactory(6), "ktx");
}
} // namespace pg::app
