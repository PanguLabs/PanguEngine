#pragma once

#include <AssetSource.h>
#include <Result.h>
#include <compare>
#include <cstdint>

namespace pg::asset::detail
{
struct BatchId
{
    std::uint64_t Value{};
    auto operator<=>(const BatchId&) const = default;
};

struct AssetSourceAccess
{
    [[nodiscard]] static bool Valid(const AssetSource& source) noexcept { return source.Data != nullptr; }
    static void Release(AssetSource& source) noexcept
    {
        source.Indexed.reset();
        source.Data.reset();
    }
    [[nodiscard]] static BatchId Batch(const AssetSource& source) noexcept { return {source.Data->Batch}; }
    [[nodiscard]] static const auto& Products(const AssetSource& source) noexcept { return source.Data->Products; }
    [[nodiscard]] static std::string Member(const AssetSource& source, ProductId id)
    {
        const auto it = source.Data->Chunks.find({.Owner = id});
        return it == source.Data->Chunks.end() ? std::string{} : it->second.Path;
    }

    // 只供 Dispatcher 整块校验前使用，未校验的字节不能交给解码器。
    [[nodiscard]] static Result<Bytes> ReadStored(const AssetSource& source, ChunkId id, std::uint64_t limit)
    {
        return source.ReadStored(id, limit);
    }
};
} // namespace pg::asset::detail
