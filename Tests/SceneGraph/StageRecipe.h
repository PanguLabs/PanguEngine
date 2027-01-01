#pragma once

#include <AssetIdentity.h>
#include <AssetRecipeEnvelope.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::scene::test
{
// 验证磁盘令牌及完整编码，再用封套中的产品身份恢复可实例化的 Recipe。
inline void ReadStageRecipe(std::string_view bytes, SceneRecipe& recipe, std::size_t expectedResources)
{
    auto rows = std::as_bytes(std::span(bytes));
    const auto body = deployment::recipe::ReadScene(rows, kMaxSceneRecipeBytes, expectedResources);
    if (!body)
    {
        FAIL() << "无效的 Stage 场景封套";
    }
    auto decoded = DecodeRecipe(*body);
    ASSERT_TRUE(decoded);
    const auto encoded = EncodeRecipe(*decoded);
    ASSERT_TRUE(encoded);
    EXPECT_EQ(*encoded, *body);
    const bool bound =
        VisitSceneResources(*decoded,
                            [&](ResourceKey& token, std::string_view kind)
                            {
                                const auto resource = deployment::recipe::ReadResource(rows);
                                if (!resource || resource->Kind != kind)
                                {
                                    return false;
                                }
                                const auto id = asset_tools::ParseAssetId(resource->Asset);
                                if (!id)
                                {
                                    return false;
                                }
                                token.Value.clear();
                                auto& product = token.Product.emplace();
                                for (std::size_t i = 0; i < 8; ++i)
                                {
                                    const auto shift = (7 - i) * 8;
                                    product.Asset.at(i) = static_cast<std::byte>(id->High >> shift);
                                    product.Asset.at(i + 8) = static_cast<std::byte>(id->Low >> shift);
                                }
                                product.SubId = resource->SubId;
                                product.Kind = resource->Kind;
                                product.Load = resource->Soft ? ResourceLoad::kSoft : ResourceLoad::kHard;
                                product.Location =
                                    resource->External ? ResourceLocation::kExternal : ResourceLocation::kLocal;
                                return true;
                            });
    ASSERT_TRUE(bound);
    ASSERT_TRUE(rows.empty());
    recipe = std::move(*decoded);
}
} // namespace pg::scene::test
