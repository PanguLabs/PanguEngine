#include <AssetIdentity.h>
#include <SceneContentTypes.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <map>

namespace pg::asset_tools
{
namespace
{
TEST(AssetIdentity, CanonicalValue)
{
    const auto id = ParseAssetId("00000000000000ABCDEF1234567890AB");
    ASSERT_TRUE(id);
    EXPECT_EQ(FormatAssetId(*id), "00000000000000abcdef1234567890ab");
    EXPECT_EQ(*id, (scene::AssetId{.High = 0xab, .Low = 0xcdef1234567890ab}));

    const scene::AssetId sceneId = *id;
    const AssetId roundTrip = sceneId;
    EXPECT_EQ(roundTrip, *id);

    EXPECT_FALSE(ParseAssetId("00000000000000000000000000000000"));
    EXPECT_FALSE(ParseAssetId("0000000000000000000000000000001"));
    EXPECT_FALSE(ParseAssetId("000000000000000000000000000000001"));
    EXPECT_FALSE(ParseAssetId("0000000000000000000000000000000g"));
}

TEST(AssetIdentity, ProductKey)
{
    const auto id = ParseAssetId("00000000000000000000000000000001");
    ASSERT_TRUE(id);
    const ProductId mainProduct(*id, 0);
    const ProductId subProduct(*id, 1);
    const ProductId lastProduct(*id, std::numeric_limits<std::uint32_t>::max());
    std::map<ProductId, scene::DocumentKind> products{
        {mainProduct, scene::DocumentKind::kScene},
        {subProduct, scene::DocumentKind::kPrefab},
        {lastProduct, scene::DocumentKind::kPrefab},
    };
    ASSERT_EQ(products.size(), 3U);
    EXPECT_FALSE(products.emplace(ProductId(*id, 0), scene::DocumentKind::kPrefab).second);
    EXPECT_EQ(products.at(mainProduct), scene::DocumentKind::kScene);
}
} // namespace
} // namespace pg::asset_tools
