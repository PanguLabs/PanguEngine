#include <NativeView.h>
#include <WindowTypes.h>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>

namespace pg::window
{
namespace
{
TEST(MacMetrics, BackingSize)
{
    constexpr Extent kContent{.Width = 720, .Height = 480};
    EXPECT_EQ(detail::BackingSize(kContent.Width, kContent.Height), kContent);
    EXPECT_EQ(detail::BackingSize(kContent.Width * 2.0, kContent.Height * 2.0), (Extent{.Width = 1440, .Height = 960}));
}

TEST(MacMetrics, EmptyAndFractionalBackingSize)
{
    EXPECT_EQ(detail::BackingSize(0.0, 480.0), Extent{});
    EXPECT_EQ(detail::BackingSize(720.0, 0.0), Extent{});
    EXPECT_EQ(detail::BackingSize(719.49, 479.5), (Extent{.Width = 719, .Height = 480}));
}

TEST(MacMetrics, InvalidAndOverflowingBackingSize)
{
    constexpr double kMaximum = std::numeric_limits<std::uint32_t>::max();
    EXPECT_EQ(detail::BackingSize(kMaximum + 0.25, 480.0),
              (Extent{.Width = std::numeric_limits<std::uint32_t>::max(), .Height = 480}));
    EXPECT_FALSE(detail::BackingSize(kMaximum + 0.5, 480.0));
    EXPECT_FALSE(detail::BackingSize(720.0, kMaximum + 0.5));
    EXPECT_FALSE(detail::BackingSize(720.0, -1.0));
    EXPECT_FALSE(detail::BackingSize(std::numeric_limits<double>::infinity(), 480.0));
    EXPECT_FALSE(detail::BackingSize(720.0, std::numeric_limits<double>::quiet_NaN()));
}
} // namespace
} // namespace pg::window
