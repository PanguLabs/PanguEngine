#include "SceneContentIdentity.h"
#include "SceneRecipeCodec.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetRecipeEnvelope.h>
#include <AssetSource.h>
#include <CpuAssetLoader.h>
#include <ModuleDeclaration.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <SceneAsset.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace pg::ecs
{
namespace
{
using namespace asset;
namespace wire = deployment::recipe;

template <class T>
std::uint64_t Storage(const std::vector<T>& values)
{
    return values.capacity() * sizeof(T);
}

std::uint64_t Storage(const std::string& value)
{
    return value.capacity() > std::string{}.capacity() ? value.capacity() + 1U : 0U;
}

std::uint64_t Storage(const scene::ResolvedTarget& target)
{
    return Storage(target.Instance) + Storage(target.Object.Placements);
}

std::uint64_t Storage(const scene::FieldRecipe& field)
{
    if (const auto* value = std::get_if<std::string>(&field.Data))
    {
        return Storage(*value);
    }
    if (const auto* resource = std::get_if<scene::ResourceKey>(&field.Data))
    {
        return Storage(resource->Value);
    }
    const auto& reference = std::get<scene::ReferenceRecipe>(field.Data);
    return Storage(reference.ExternalBinding) + (reference.Target ? Storage(*reference.Target) : 0U);
}

using Site = std::tuple<std::string, std::uint32_t, std::string_view, bool, bool>;
[[nodiscard]] bool BindResources(SceneAsset& value, wire::Wire bytes, const ProductInfo& product)
{
    // Catalog 与生效字段的顺序可以不同。每行只消耗一条匹配记录，保留同目标的多条边。
    std::multimap<Site, ProductId> remaining;
    for (const auto& edge : product.Dependencies)
    {
        if (edge.Scope != ReferenceScope::kRuntime)
        {
            return false;
        }
        remaining.emplace(Site{wire::IdText(edge.Id.Asset.Bytes), edge.Id.SubId, edge.Kind,
                               edge.Load == LoadPolicy::kSoft, edge.Location == LocationPolicy::kExternal},
                          edge.Id);
    }
    auto& rows = value.Resources;
    rows.reserve(remaining.size());
    const bool matched = scene::VisitSceneResources(
        value.Recipe,
        [&](scene::ResourceKey& /*token*/, std::string_view expected)
        {
            const auto row = wire::ReadResource(bytes);
            if (!row || (!expected.empty() && row->Kind != expected))
            {
                return false;
            }
            const auto it = remaining.find({std::string{row->Asset}, row->SubId, row->Kind, row->Soft, row->External});
            if (it == remaining.end())
            {
                return false;
            }
            rows.push_back({
                .Id = it->second,
                .Kind = std::string{row->Kind},
                .Load = row->Soft ? LoadPolicy::kSoft : LoadPolicy::kHard,
                .Location = row->External ? LocationPolicy::kExternal : LocationPolicy::kLocal,
            });
            remaining.erase(it);
            return true;
        });
    return matched && bytes.empty() && remaining.empty();
}

struct SceneCodec
{
    [[nodiscard]] static Result<Footprint> Estimate(const ProductInfo& product)
    {
        const auto limit = wire::SceneLimit(scene::kMaxSceneRecipeBytes, product.Dependencies.size());
        if (product.Encoding != "scene-recipe" || !limit || product.BlockSize > *limit ||
            product.BlockSize > (std::numeric_limits<std::uint64_t>::max() - sizeof(SceneAsset)) / 64U ||
            product.Dependencies.size() > product.BlockSize / 39U)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        // 包含 JSON DOM、引用索引、实例路径副本及封套资源行。场景编码器限制路径深度为 64。
        return Footprint{
            .ResidentBytes = sizeof(SceneAsset) + (product.BlockSize * 32U),
            .ScratchBytes = sizeof(SceneAsset) + (product.BlockSize * 64U),
        };
    }
    [[nodiscard]] static Result<SceneAsset> Read(const DecodeInput& input)
    {
        const auto invalid = std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        auto bytes = input.Block().View();
        const auto& product = input.Product();
        const auto body = wire::ReadScene(bytes, scene::kMaxSceneRecipeBytes, product.Dependencies.size());
        if (!body)
        {
            return invalid;
        }
        auto decoded = scene::detail::DecodeSceneRecipe(*body);
        if (!decoded || scene::detail::WriteId(scene::SceneRootAsset(*decoded)) != wire::IdText(product.Id.Asset.Bytes))
        {
            return invalid;
        }
        SceneAsset value{.Recipe = std::move(*decoded), .Resources = {}};
        if (!BindResources(value, bytes, product))
        {
            return std::unexpected(MakeAssetError(AssetError::kUndeclaredDependency));
        }
        return value;
    }

    static std::uint64_t Size(const SceneAsset& value)
    {
        const auto& recipe = value.Recipe;
        auto bytes =
            sizeof(value) + Storage(value.Resources) + Storage(recipe.Instances) + Storage(recipe.Dependencies);
        for (const auto& row : value.Resources)
        {
            bytes += Storage(row.Kind);
        }
        for (const auto& dependency : recipe.Dependencies)
        {
            bytes += Storage(dependency.Instance) + Storage(dependency.Target);
            if (const auto* field = std::get_if<scene::FieldKey>(&dependency.Cause))
            {
                bytes += Storage(field->Object.Placements);
            }
        }
        for (const auto& instance : recipe.Instances)
        {
            bytes += Storage(instance.Placement) + Storage(instance.Nodes);
            if (instance.Anchor)
            {
                bytes += Storage(*instance.Anchor);
            }
            for (const auto& node : instance.Nodes)
            {
                bytes += Storage(node.Key.Placements) + Storage(node.Name) + Storage(node.Components);
                if (node.Parent)
                {
                    bytes += Storage(node.Parent->Placements);
                }
                for (const auto& component : node.Components)
                {
                    bytes += Storage(component.Fields);
                    for (const auto& field : component.Fields)
                    {
                        bytes += Storage(field);
                    }
                }
            }
        }
        return bytes;
    }
};
} // namespace
Status RegisterSceneLoader(module::RegistrationContext& context) noexcept
{
    constexpr module::DeclarationId kFactory{.Bytes = {std::byte{0xdb}, std::byte{0x43}, std::byte{0x02}}};
    return asset::DeclareCpuLoader<SceneAsset, SceneCodec>(context, kFactory, "scene-recipe");
}
} // namespace pg::ecs
