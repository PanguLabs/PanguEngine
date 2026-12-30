#include "AssetSourceAdapter.h"
#include "Catalog.h"
#include "CatalogSet.h"
#include "Entry.h"
#include "FileSource.h"
#include "MemberPath.h"

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <ModuleCodePin.h>
#include <Result.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace pg::asset::detail
{
namespace
{
template <std::size_t Size>
[[nodiscard]] bool DecodeHex(std::string_view text, std::array<std::byte, Size>& bytes)
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    if (text.size() != Size * 2)
    {
        return false;
    }
    for (auto& byte : bytes)
    {
        const auto high = kDigits.find(text.front());
        const auto low = kDigits.find(text.at(1));
        if (high == std::string_view::npos || low == std::string_view::npos)
        {
            return false;
        }
        byte = static_cast<std::byte>((high * 16U) + low);
        text.remove_prefix(2);
    }
    return true;
}

[[nodiscard]] std::optional<ProductId> Convert(const deployment::ProductKey& key)
{
    ProductId id;
    id.SubId = key.SubId;
    if (!DecodeHex(key.Asset, id.Asset.Bytes) || id.Asset == AssetId{})
    {
        return std::nullopt;
    }
    return id;
}

[[nodiscard]] std::optional<std::string> NormalizeKey(std::string_view key)
{
    if (!key.starts_with('/'))
    {
        return std::nullopt;
    }
    auto normalized = deployment::MemberKey(key.substr(1));
    return normalized ? std::optional{"/" + *normalized} : std::nullopt;
}

[[nodiscard]] Status AppendDependency(ProductInfo& product, const deployment::CatalogDependency& edge,
                                      const deployment::DeploymentView& view)
{
    const auto id = Convert(edge.Id);
    if (!id || (edge.Load != "Hard" && edge.Load != "Soft") ||
        (edge.Location != "Local" && edge.Location != "External") || edge.Scope != "Runtime" ||
        (edge.Location == "External") != edge.Provider.has_value())
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    const auto installed = view.Index.Products.find(edge.Id);
    if (installed != view.Index.Products.end() && installed->second.Product.Kind != edge.Kind)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    if (installed == view.Index.Products.end() && (edge.Load == "Hard" || edge.Location == "Local"))
    {
        return std::unexpected(MakeAssetError(AssetError::kMissingProvider));
    }
    if (edge.Location == "External")
    {
        const auto& declarations = view.Entry.Install.ExternalProducts;
        const auto declared = declarations.find(edge.Id);
        if (declared == declarations.end() || declared->second.Provider != edge.Provider ||
            declared->second.Kind != edge.Kind || (edge.Load == "Hard" && !declared->second.Required))
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
    }
    product.Dependencies.push_back({
        .Ordinal = product.Dependencies.size(),
        .Id = *id,
        .Kind = edge.Kind,
        .Load = edge.Load == "Hard" ? LoadPolicy::kHard : LoadPolicy::kSoft,
        .Location = edge.Location == "Local" ? LocationPolicy::kLocal : LocationPolicy::kExternal,
        .Scope = ReferenceScope::kRuntime,
        .Provider = edge.Provider,
    });
    return {};
}

[[nodiscard]] Status CheckProviders(const deployment::DeploymentView& view)
{
    const auto& bindings = view.Entry.Catalogs;
    if (bindings.size() != view.Index.Owners.size())
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    for (std::size_t ordinal = 0; ordinal < bindings.size(); ++ordinal)
    {
        const auto& binding = bindings.at(ordinal);
        const auto owner = view.Entry.Install.Owners.find(binding.Owner);
        if (view.Index.Owners.at(ordinal) != binding.Owner || binding.Provider.empty() ||
            owner == view.Entry.Install.Owners.end() || !owner->second.Enabled || owner->second.Dlc ||
            owner->second.Provider != binding.Provider)
        {
            return std::unexpected(MakeAssetError(AssetError::kMissingProvider));
        }
    }
    if (!deployment::CheckStartupProviders(view.Index))
    {
        return std::unexpected(MakeAssetError(AssetError::kMissingProvider));
    }
    return {};
}
} // namespace

struct AssetSourceAdapter
{
    using Snapshot = AssetSource::Snapshot;

    [[nodiscard]] static Status AddChunk(Snapshot& output, const deployment::DeploymentView& view,
                                         const deployment::BlockKey& key, ChunkId chunk, std::string_view name,
                                         std::size_t ordinal)
    {
        const auto it = view.Index.Blocks.find(key);
        if (it == view.Index.Blocks.end() || it->second.CatalogOrdinal != ordinal ||
            ordinal >= view.Entry.Catalogs.size())
        {
            return std::unexpected(MakeAssetError(AssetError::kUnknownChunk));
        }
        const auto& member = it->second.Member;
        const auto& binding = view.Entry.Catalogs.at(ordinal);
        ChunkInfo info{.Size = member.Size};
        if (member.Name != name || member.Storage != "file" || !DecodeHex(member.Sha256, info.Sha256) ||
            (chunk.Kind == ChunkKind::kInputIndex && binding.Owner != "Project"))
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        output.Chunks.emplace(
            chunk, AssetSource::StoredChunk{.Info = info, .Path = deployment::BlockMemberPath(binding, name)});
        return {};
    }

    [[nodiscard]] static Status AddProduct(Snapshot& output, const deployment::DeploymentView& view,
                                           const deployment::ProductKey& key, const deployment::IndexedProduct& indexed)
    {
        const auto& product = indexed.Product;
        const auto id = Convert(key);
        const auto ordinal = indexed.CatalogOrdinal;
        if (!id || product.Id != key || ordinal >= view.Entry.Catalogs.size())
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        const auto& binding = view.Entry.Catalogs.at(ordinal);
        ProductInfo info{
            .Id = *id,
            .Kind = product.Kind,
            .Encoding = product.Encoding,
            .EncodingVersion = product.EncodingVersion,
            .Key = product.Key,
            .Owner = binding.Owner,
            .Provider = binding.Provider,
            .Dependencies = {},
            .Tags = product.Tags,
            .Member = product.Member,
            .RecipeDigest = {},
        };
        info.Dependencies.reserve(product.Dependencies.size());
        for (const auto& edge : product.Dependencies)
        {
            if (auto added = AppendDependency(info, edge, view); !added)
            {
                return added;
            }
        }
        if (product.Key)
        {
            const auto normalized = NormalizeKey(*product.Key);
            if (!normalized || key.SubId != 0 || !output.Keys.emplace(*normalized, *id).second)
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
            }
        }
        const ChunkId chunk{.Owner = *id, .Kind = ChunkKind::kMain};
        if (auto status = AddChunk(output, view, {.Owner = key, .Kind = deployment::BlockKind::kMain}, chunk,
                                   product.Member, ordinal);
            !status)
        {
            return status;
        }
        info.BlockSize = output.Chunks.at(chunk).Info.Size;
        output.Products.emplace(*id, std::move(info));
        return {};
    }

    [[nodiscard]] static Status Project(Snapshot& output, const deployment::DeploymentView& view)
    {
        if (auto checked = CheckProviders(view); !checked)
        {
            return checked;
        }
        bool hasMappings = false;
        for (const auto& [key, indexed] : view.Index.Products)
        {
            if (auto added = AddProduct(output, view, key, indexed); !added)
            {
                return added;
            }
            hasMappings |= indexed.Product.Kind == "InputMapping";
        }
        if (hasMappings)
        {
            const deployment::BlockKey index{
                .Owner = deployment::Package{},
                .Kind = deployment::BlockKind::kInputIndex,
            };
            const auto it = view.Index.Blocks.find(index);
            if (it == view.Index.Blocks.end())
            {
                return std::unexpected(MakeAssetError(AssetError::kUnknownChunk));
            }
            if (auto added = AddChunk(output, view, index, {.Owner = Package{}, .Kind = ChunkKind::kInputIndex},
                                      deployment::kInputIndexName, it->second.CatalogOrdinal);
                !added)
            {
                return added;
            }
        }
        // 仅从 v1 允许的键逐条投影，拒绝额外的块用途与非零序号。
        if (output.Chunks.size() != view.Index.Blocks.size())
        {
            return std::unexpected(MakeAssetError(AssetError::kUnknownChunk));
        }
        for (const auto& [key, external] : view.Entry.Install.ExternalProducts)
        {
            const auto id = Convert(key);
            if (!id)
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
            }
            const auto product = output.Products.find(*id);
            const bool installed = product != output.Products.end();
            if (installed && (external.Dlc || product->second.Owner != external.Owner ||
                              product->second.Provider != external.Provider || product->second.Kind != external.Kind))
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
            }
            if (!installed && external.Required)
            {
                return std::unexpected(MakeAssetError(AssetError::kMissingProvider));
            }
            output.Externals.emplace(*id, ExternalInfo{
                                              .Owner = external.Owner,
                                              .Provider = external.Provider,
                                              .Kind = external.Kind,
                                              .Required = external.Required,
                                              .Dlc = external.Dlc,
                                              .Installed = installed,
                                          });
        }
        return {};
    }

    [[nodiscard]] static Result<AssetSource> Make(std::shared_ptr<const deployment::DeploymentView> view,
                                                  module::ModuleCodePin pin)
    {
        // 包别名共享退役状态；Snapshot 逆序析构，Reader 的调用和析构均在 Pin 保护内。
        Snapshot snapshot{
            .Pin = std::move(pin),
            .Read = [source = view->Source](std::string_view path, std::uint64_t limit) -> Result<Bytes>
            {
                auto bytes = source.Read(path, limit);
                if (!bytes)
                {
                    return std::unexpected(MakeAssetError(bytes.error().Code == deployment::DeploymentErrorCode::kLimit
                                                              ? AssetError::kLimitExceeded
                                                              : AssetError::kReadFailed));
                }
                return std::move(*bytes);
            },
            .NormalizeKey = NormalizeKey,
            .Products = {},
            .Externals = {},
            .Keys = {},
            .Chunks = {},
        };
        const auto projected = view->Source.HasReader()
                                   ? Project(snapshot, *view)
                                   : Status{std::unexpected(MakeAssetError(AssetError::kInvalidSource))};
        // 目录与读取器均已独立持有。包括拒绝路径在内，在代码保护释放前归还原视图。
        view.reset();
        if (!projected)
        {
            return std::unexpected(projected.error());
        }
        return AssetSource::Admit(std::move(snapshot));
    }
};
} // namespace pg::asset::detail

namespace pg::deployment
{
std::optional<asset::ProductId> ToProductId(const ProductKey& key) { return asset::detail::Convert(key); }

Result<asset::AssetSource> MakeAssetSource(std::shared_ptr<const DeploymentView> view, module::ModuleCodePin pin)
{
    if (!view)
    {
        return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidSource));
    }
    return asset::detail::AssetSourceAdapter::Make(std::move(view), std::move(pin));
}
} // namespace pg::deployment
