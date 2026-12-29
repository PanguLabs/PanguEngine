#pragma once

#include <AssetIdentityTypes.h>
#include <ModuleCodePin.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::asset
{
namespace detail
{
struct AssetSourceAccess;
struct AssetSourceAdapter;
} // namespace detail

using Bytes = std::vector<std::byte>;
using ByteView = std::span<const std::byte>;

enum class LoadPolicy : std::uint8_t
{
    kHard,
    kSoft,
};
enum class LocationPolicy : std::uint8_t
{
    kLocal,
    kExternal,
};
enum class ReferenceScope : std::uint8_t
{
    kRuntime,
};

struct AssetDependency
{
    // Catalog v1 仅保留边的出现顺序，具体字段由领域 Recipe 给出。
    std::size_t Ordinal{};
    ProductId Id;
    std::string Kind;
    LoadPolicy Load{};
    LocationPolicy Location{};
    ReferenceScope Scope{};
    std::optional<std::string> Provider;
    bool operator==(const AssetDependency&) const = default;
};

struct ProductInfo
{
    ProductId Id;
    std::string Kind;
    std::string Encoding;
    std::uint32_t EncodingVersion{};
    std::optional<std::string> Key;
    std::string Owner;
    std::string Provider;
    std::vector<AssetDependency> Dependencies;
    std::vector<std::string> Tags;
    std::string Member;
    std::uint64_t BlockSize{};
    // 可选的领域索引摘要。它与物理块的 SHA-256 分别校验。
    std::optional<std::uint64_t> RecipeDigest;
};

struct ExternalInfo
{
    std::string Owner;
    std::string Provider;
    std::string Kind;
    bool Required{};
    bool Dlc{};
    bool Installed{};
};

struct ChunkInfo
{
    std::uint64_t Size{};
    std::array<std::byte, 32> Sha256{};
};

// 同一次接纳的副本共享不可变快照。查询可并发，借用至最后一个副本释放。
class PG_ASSET_API AssetSource final
{
public:
    [[nodiscard]] const ProductInfo* FindProduct(ProductId id) const noexcept;
    [[nodiscard]] const ProductInfo* FindKey(std::string_view key) const;
    [[nodiscard]] const ExternalInfo* FindExternal(ProductId id) const noexcept;
    [[nodiscard]] const ChunkInfo* FindChunk(ChunkId id) const noexcept;
    // 在同一来源上附加已验证索引的完整产品集合。已有快照和物理读取批次不变。
    [[nodiscard]] Result<AssetSource> WithRecipeDigests(std::string_view kind,
                                                        const std::map<ProductId, std::uint64_t>& digests) const;

private:
    friend struct detail::AssetSourceAccess;
    friend struct detail::AssetSourceAdapter;
    struct StoredChunk
    {
        ChunkInfo Info;
        std::string Path;
    };

    struct Snapshot
    {
        // 逆序释放，后端和回调的销毁代码受保护。
        module::ModuleCodePin Pin;
        std::function<Result<Bytes>(std::string_view, std::uint64_t)> Read;
        std::optional<std::string> (*NormalizeKey)(std::string_view){};
        std::map<ProductId, ProductInfo> Products;
        std::map<ProductId, ExternalInfo> Externals;
        std::map<std::string, ProductId, std::less<>> Keys;
        std::map<ChunkId, StoredChunk> Chunks;
        std::uint64_t Batch{};
    };
    explicit AssetSource(std::shared_ptr<const Snapshot> snapshot) noexcept;
    [[nodiscard]] static Result<AssetSource> Admit(Snapshot&& snapshot);
    [[nodiscard]] Result<Bytes> ReadStored(ChunkId id, std::uint64_t limit) const;
    std::shared_ptr<const Snapshot> Data;
    std::shared_ptr<const std::map<ProductId, ProductInfo>> Indexed;
};
} // namespace pg::asset
