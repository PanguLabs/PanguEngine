#include "InputIndex.h"
#include "InputRecipe.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <CpuAssetLoader.h>
#include <InputMapping.h>
#include <MappingAsset.h>
#include <ModuleDeclaration.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pg::input
{
namespace
{
using namespace asset;
constexpr auto kInvalid = MakeAssetError(AssetError::kInvalidSource);
constexpr std::uint64_t kMaxInputBytes = 64ULL * 1024U * 1024U;
struct MappingCodec
{
    [[nodiscard]] static Result<Footprint> Estimate(const ProductInfo& product)
    {
        if (product.Encoding != "input-recipe" || !product.RecipeDigest || !product.Dependencies.empty() ||
            product.BlockSize > kMaxInputBytes)
        {
            return std::unexpected(kInvalid);
        }
        // 块长度在上方限定为 64 MiB。读入后先无分配地统计实际对象数，再追加 DOM 预留。
        return Footprint{
            .ResidentBytes = sizeof(MappingProduct) + (product.BlockSize * 4U),
            .ScratchBytes = sizeof(MappingProduct),
        };
    }

    [[nodiscard]] static Result<MappingProduct> Read(const DecodeInput& input)
    {
        const auto bytes = input.Block().View();
        const auto& product = input.Product();
        if (content::RecipeDigest(bytes) != product.RecipeDigest)
        {
            return std::unexpected(kInvalid);
        }
        const auto recipe = content::RecipeView::Inspect(bytes);
        if (!recipe)
        {
            return std::unexpected(kInvalid);
        }
        // 除文本缓冲及拷贝外，分别预留字段树节点和字符串对象、绑定 map、
        // DOM 数组扩容、绑定向量和 Validate 的两个索引。常量部分覆盖解析栈与诊断。
        std::uint64_t scratch = 4096;
        const auto add = [&scratch](std::uint64_t count, std::uint64_t stride)
        {
            if (count > (std::numeric_limits<std::uint64_t>::max() - scratch) / stride)
            {
                return false;
            }
            scratch += count * stride;
            return true;
        };
        if (!add(bytes.size(), 8) || !add(recipe->FieldCount(), 256) ||
            !add(recipe->BindingCount(), 512 + sizeof(Binding)))
        {
            return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
        }
        if (auto status = input.Grow({.ScratchBytes = scratch}); !status)
        {
            return std::unexpected(status.error());
        }
        auto value = content::DecodeRecipe(std::bit_cast<MappingId>(product.Id.Asset), *recipe);
        if (!value)
        {
            return std::unexpected(kInvalid);
        }
        return MappingProduct{.Mapping = std::move(*value)};
    }
    static std::uint64_t Size(const MappingProduct& product)
    {
        const auto& bindings = product.Mapping.Bindings;
        std::uint64_t size = sizeof(product) + (bindings.capacity() * sizeof(Binding));
        for (const auto& binding : bindings)
        {
            const auto& key = binding.Action.Key;
            if (key.capacity() > std::string{}.capacity())
            {
                size += key.capacity() + 1;
            }
        }
        return size;
    }
};
} // namespace

Result<asset::AssetSource> BindMappingIndex(const asset::AssetSource& source, std::span<const MappingMember> entries)
{
    std::map<ProductId, std::uint64_t> digests;
    for (const auto& entry : entries)
    {
        const ProductId id{.Asset = std::bit_cast<AssetId>(entry.Id)};
        const auto* product = source.FindProduct(id);
        if (product == nullptr || product->Kind != AssetType<MappingProduct>::kKind || product->Member != entry.Path ||
            product->Encoding != "input-recipe" || product->EncodingVersion != 1 ||
            entry.Path != content::RecipeMember(entry.Id) || !digests.emplace(id, entry.Digest).second)
        {
            return std::unexpected(kInvalid);
        }
    }
    return source.WithRecipeDigests(AssetType<MappingProduct>::kKind, digests);
}

Status RegisterMappingLoader(module::RegistrationContext& context) noexcept
{
    constexpr module::DeclarationId kFactory{.Bytes = {std::byte{0xdb}, std::byte{0x43}, std::byte{0x01}}};
    return asset::DeclareCpuLoader<MappingProduct, MappingCodec>(context, kFactory, "input-recipe");
}
} // namespace pg::input
