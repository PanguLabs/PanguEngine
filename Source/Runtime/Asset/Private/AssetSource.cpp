#include <AssetSource.h>

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <Result.h>
#include <atomic>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <string_view>
#include <utility>

namespace pg::asset
{
namespace
{
template <class Map>
[[nodiscard]] const auto* Lookup(const Map& table, const typename Map::key_type& key) noexcept
{
    const auto match = table.find(key);
    return match == table.end() ? nullptr : &match->second;
}
} // namespace

AssetSource::AssetSource(std::shared_ptr<const Snapshot> snapshot) noexcept
    : Data(std::move(snapshot))
{
}

Result<AssetSource> AssetSource::Admit(Snapshot&& snapshot)
{
    // 批次仅区分来源，快照的发布同步由持有者负责；耗尽后禁止回绕。
    static std::atomic<std::uint64_t> last{};
    auto previous = last.load(std::memory_order_relaxed);
    while (previous != std::numeric_limits<std::uint64_t>::max())
    {
        if (last.compare_exchange_weak(previous, previous + 1, std::memory_order_relaxed))
        {
            snapshot.Batch = previous + 1;
            return AssetSource{std::make_shared<const Snapshot>(std::move(snapshot))};
        }
    }
    return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
}

const ProductInfo* AssetSource::FindProduct(ProductId id) const noexcept
{
    if (!Data)
    {
        return nullptr;
    }
    const auto* indexed = Indexed ? Lookup(*Indexed, id) : nullptr;
    return indexed != nullptr ? indexed : Lookup(Data->Products, id);
}

Result<AssetSource> AssetSource::WithRecipeDigests(std::string_view kind,
                                                   const std::map<ProductId, std::uint64_t>& digests) const
{
    const auto invalid = std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    if (!Data || Indexed || kind.empty())
    {
        return invalid;
    }
    std::map<ProductId, ProductInfo> indexed;
    for (const auto& [id, product] : Data->Products)
    {
        if (product.Kind != kind)
        {
            continue;
        }
        const auto* digest = Lookup(digests, id);
        if (digest == nullptr)
        {
            return invalid;
        }
        indexed.emplace(id, product).first->second.RecipeDigest = *digest;
    }
    if (indexed.size() != digests.size())
    {
        return invalid;
    }
    AssetSource result{Data};
    if (!indexed.empty())
    {
        result.Indexed = std::make_shared<const decltype(indexed)>(std::move(indexed));
    }
    return result;
}

const ProductInfo* AssetSource::FindKey(std::string_view key) const
{
    const auto normalized = Data->NormalizeKey(key);
    const auto* id = normalized ? Lookup(Data->Keys, *normalized) : nullptr;
    return id != nullptr ? FindProduct(*id) : nullptr;
}

const ExternalInfo* AssetSource::FindExternal(ProductId id) const noexcept { return Lookup(Data->Externals, id); }

const ChunkInfo* AssetSource::FindChunk(ChunkId id) const noexcept
{
    const auto* chunk = Lookup(Data->Chunks, id);
    return chunk != nullptr ? &chunk->Info : nullptr;
}

Result<Bytes> AssetSource::ReadStored(ChunkId id, std::uint64_t limit) const
{
    const auto* chunk = Lookup(Data->Chunks, id);
    if (chunk == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kUnknownChunk));
    }
    if (chunk->Info.Size > limit)
    {
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    return Data->Read(chunk->Path, chunk->Info.Size);
}
} // namespace pg::asset
