#include "Backends/ForgeOverlayUpload.h"

#include <OverlayDraw.h>
#include <PanguPlatform.h>
#include <RendererTypes.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace pg::renderer::detail
{
namespace
{
TEST(OverlayUpload, Rectangles)
{
    constexpr PixelSize kAtlas{.Width = 10, .Height = 8};
    constexpr OverlayRect kFull{.X = 0, .Y = 0, .Width = kAtlas.Width, .Height = kAtlas.Height};
    constexpr OverlayRect kPartial{.X = 3, .Y = 5, .Width = 7, .Height = 2};
    constexpr OverlayUploadAlignment kRgba8{.RowPitch = 4, .Offset = 4};
    constexpr OverlayUploadAlignment kD3D12{.RowPitch = 256, .Offset = 512};
    constexpr std::size_t kFullPitch = 40;
    constexpr std::size_t kPartialBytes = 28;

    const auto full = PlanOverlayCopy(kAtlas, kFull, 0, kRgba8);
    if (!full)
    {
        FAIL() << "Full atlas must have a valid staging layout.";
    }
    EXPECT_EQ(full->Offset, 0U);
    EXPECT_EQ(full->RowBytes, kFullPitch);
    EXPECT_EQ(full->RowPitch, kFullPitch);
    EXPECT_EQ(full->End, 320U);
    EXPECT_TRUE(full->Covers(kAtlas));

    const auto partial = PlanOverlayCopy(kAtlas, kPartial, full->End, kRgba8);
    if (!partial)
    {
        FAIL() << "Atlas subrectangle must have a valid staging layout.";
    }
    EXPECT_EQ(partial->Region.X, 3U);
    EXPECT_EQ(partial->Region.Y, 5U);
    EXPECT_EQ(partial->Region.Width, 7U);
    EXPECT_EQ(partial->Region.Height, 2U);
    EXPECT_EQ(partial->RowBytes, kPartialBytes);
    EXPECT_EQ(partial->RowPitch, kPartialBytes);
    EXPECT_EQ(partial->RowLength(), 7U);
    EXPECT_EQ(partial->Offset, full->End);
    EXPECT_EQ(partial->End, 376U);
    EXPECT_FALSE(partial->Covers(kAtlas));

    const auto aligned = PlanOverlayCopy(kAtlas, kPartial, partial->End, kD3D12);
    if (!aligned)
    {
        FAIL() << "Aligned staging layout must follow the previous rectangle.";
    }
    EXPECT_EQ(aligned->RowBytes, kPartialBytes);
    EXPECT_EQ(aligned->RowPitch, 256U);
    EXPECT_EQ(aligned->Offset, 512U);
    EXPECT_EQ(aligned->End, 1024U);

    constexpr auto kUnwritten = std::byte{0x55};
    constexpr auto kOriginal = std::byte{0x11};
    constexpr auto kFirstRow = std::byte{0x22};
    constexpr auto kSecondRow = std::byte{0x33};
    std::array<std::byte, 1024> mapped{};
    mapped.fill(kUnwritten);
    std::array<std::byte, kFullPitch * kAtlas.Height> atlas{};
    atlas.fill(kOriginal);
    ASSERT_TRUE(WriteOverlayCopy(mapped, *full, kFullPitch, atlas));
    EXPECT_TRUE(std::ranges::equal(std::span{mapped}.first(full->End), atlas));

    // 子矩形来自整张源图，第二行仍使用整图步长。
    std::array<std::byte, kFullPitch + kPartialBytes> source{};
    std::ranges::fill(std::span{source}.first(kPartialBytes), kFirstRow);
    std::ranges::fill(std::span{source}.subspan(kFullPitch), kSecondRow);
    EXPECT_FALSE(WriteOverlayCopy(mapped, *partial, kFullPitch, std::span{source}.first(source.size() - 1)));
    EXPECT_EQ(mapped.at(partial->Offset), kUnwritten);
    ASSERT_TRUE(WriteOverlayCopy(mapped, *partial, kFullPitch, source));
    ASSERT_TRUE(WriteOverlayCopy(mapped, *aligned, kFullPitch, source));

    for (const auto& copy : {*partial, *aligned})
    {
        auto result = atlas;
        for (std::size_t row = 0; row < copy.Region.Height; ++row)
        {
            const auto dest =
                ((copy.Region.Y + row) * kFullPitch) + (static_cast<std::size_t>(copy.Region.X) * kRgba8.RowPitch);
            const auto staged = copy.Offset + (row * copy.RowPitch);
            std::ranges::copy(std::span{mapped}.subspan(staged, copy.RowBytes),
                              std::span{result}.subspan(dest).begin());
        }
        for (std::size_t y = 0; y < kAtlas.Height; ++y)
        {
            for (std::size_t xByte = 0; xByte < kFullPitch; ++xByte)
            {
                auto expected = kOriginal;
                if (xByte >= (kFullPitch - kPartialBytes) && (y == kPartial.Y || y == kPartial.Y + 1))
                {
                    expected = y == kPartial.Y ? kFirstRow : kSecondRow;
                }
                EXPECT_EQ(result.at((y * kFullPitch) + xByte), expected);
            }
        }
    }
    EXPECT_EQ(mapped.at(aligned->Offset + aligned->RowBytes), kUnwritten);
    EXPECT_EQ(mapped.at(aligned->End - 1), kUnwritten);

    constexpr auto kMax = std::numeric_limits<std::uint32_t>::max();
    EXPECT_TRUE(PlanOverlayCopy(kAtlas, {.X = 9, .Y = 7, .Width = 1, .Height = 1}, 0, kRgba8));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, {.X = 4, .Y = 5, .Width = 7, .Height = 2}, 0, kRgba8));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, {.X = 3, .Y = 7, .Width = 7, .Height = 2}, 0, kRgba8));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, {.X = kMax, .Y = 0, .Width = 2, .Height = 1}, 0, kRgba8));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, {.X = 0, .Y = 0, .Width = 0, .Height = 1}, 0, kRgba8));
    EXPECT_FALSE(
        PlanOverlayCopy({.Width = kMax, .Height = 1}, {.X = 0, .Y = 0, .Width = kMax, .Height = 1}, 0, kRgba8));
    EXPECT_FALSE(
        PlanOverlayCopy({.Width = 1, .Height = kMax}, {.X = 0, .Y = 0, .Width = 1, .Height = kMax}, 0, kRgba8));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, kPartial, kMax - kPartialBytes, kRgba8));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, kPartial, kMax, kD3D12));
    EXPECT_FALSE(PlanOverlayCopy(kAtlas, kPartial, std::numeric_limits<std::uint64_t>::max(), kRgba8));
}

#if PG_PLATFORM_MACOS
TEST(OverlayUpload, MetalRgba8BlitLayout)
{
    // Metal 的二维 buffer-to-texture blit 以像素大小对齐行距和偏移。
    constexpr OverlayUploadAlignment kAlignment{.RowPitch = kOverlayPixelBytes, .Offset = kOverlayPixelBytes};
    constexpr PixelSize kExtent{.Width = 11, .Height = 9};
    constexpr OverlayRect kRegion{.X = 2, .Y = 3, .Width = 3, .Height = 2};
    const auto copy = PlanOverlayCopy(kExtent, kRegion, 5, kAlignment);
    if (!copy)
    {
        FAIL() << "Metal blit layout must align the offset to a complete RGBA8 pixel.";
    }
    EXPECT_EQ(copy->Offset, 8U);
    EXPECT_EQ(copy->RowPitch, 12U);
    EXPECT_EQ(copy->RowBytes, 12U);
    EXPECT_EQ(copy->End, 32U);
}
#endif
} // namespace
} // namespace pg::renderer::detail
