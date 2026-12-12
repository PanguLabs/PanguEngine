#include "PanguForgeFileLoad.h"
#include <array>
#include <cstdint>

#include <gtest/gtest.h>

namespace pg::forge
{
namespace
{
TEST(ForgeFileLoad, TextureExtentUsesBothAxesOfDeviceLimit)
{
    EXPECT_TRUE(ValidTextureExtent(16384, 1, 16384));
    EXPECT_FALSE(ValidTextureExtent(16385, 1, 16384));
    EXPECT_FALSE(ValidTextureExtent(1, 8193, 8192));
    EXPECT_FALSE(ValidTextureExtent(1, 0, 16384));
    EXPECT_FALSE(ValidTextureExtent(65536, 1, 65536));
}

TEST(ForgeFileLoad, TextureUploadIncludesRowSliceAndStagingAlignment)
{
    EXPECT_EQ(TextureUploadSize(3, 3, {256, 512, 1}), 1024U);
    EXPECT_EQ(TextureUploadSize(3, 3, {1, 16, 1}), 48U);
    EXPECT_EQ(TextureUploadSize(3, 3, {1, 16, 256}), 256U);
    EXPECT_EQ(TextureUploadSize(32767, 32767, {256, 512, 1}), 4294836224U);
    EXPECT_FALSE(TextureUploadSize(32767, 32768, {256, 512, 1}));
    EXPECT_FALSE(TextureUploadSize(32768, 32767, {1, 262144, 1}));
    EXPECT_FALSE(TextureUploadSize(32768, 32767, {1, 16, 262144}));
}

TEST(ForgeFileLoad, VulkanFslTableSelectsMatchingVariantAndRejectsIncompletePayloads)
{
    constexpr FslHeader kHeader{.Magic = {'@', 'F', 'S', 'L'}, .VariantCount = 3, .Metadata = {}};
    auto table = std::to_array<FslVariant>({
        {.Hash = 0, .Offset = 108, .Size = 4},
        {.Hash = 1, .Offset = 112, .Size = 4},
        {.Hash = 2, .Offset = 116, .Size = 4},
    });
    const auto valid = [&](std::uint64_t size, std::uint64_t hash)
    {
        unsigned i{};
        return ValidateShaderVariants(size, kHeader, hash,
                                      [&](FslVariant& entry)
                                      {
                                          entry = table.at(i++);
                                          return true;
                                      });
    };
    EXPECT_TRUE(valid(120, 1));
    EXPECT_FALSE(valid(120, 3));
    EXPECT_FALSE(valid(107, 1));
    EXPECT_FALSE(valid(119, 1));
    ++table.back().Offset;
    EXPECT_FALSE(valid(121, 1));
}
} // namespace
} // namespace pg::forge
