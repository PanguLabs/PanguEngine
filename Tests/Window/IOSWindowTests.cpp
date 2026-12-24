#include <IOSWindow.h>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>

namespace pg::window::ios
{
namespace
{
TEST(IOSWindow, PointsAndPixels)
{
    const auto metrics = Measure(390.5, 844.0, 3.0);
    EXPECT_DOUBLE_EQ(metrics.Width, 390.5);
    EXPECT_DOUBLE_EQ(metrics.Height, 844.0);
    EXPECT_DOUBLE_EQ(metrics.Scale, 3.0);
    EXPECT_EQ(metrics.PixelWidth, 1172U);
    EXPECT_EQ(metrics.PixelHeight, 2532U);
    EXPECT_EQ(Measure(0.0, 844.0, 3.0).PixelWidth, 0U);

    TouchStream stream;
    const int finger = 0;
    const auto first = stream.Accept(&finger, Phase::kStart, 12.5F, 20.F);
    if (!first)
    {
        FAIL() << "Expected a start contact";
    }
    EXPECT_FLOAT_EQ(first->X, 12.5F);
    EXPECT_FLOAT_EQ(first->Y, 20.F);
}

TEST(IOSWindow, InvalidPixels)
{
    constexpr auto kInfinity = std::numeric_limits<double>::infinity();
    constexpr auto kMaxPixels = static_cast<double>(std::numeric_limits<std::uint32_t>::max());
    EXPECT_EQ(Measure(-1.0, 844.0, 3.0).PixelWidth, 0U);
    EXPECT_EQ(Measure(390.0, kInfinity, 3.0).PixelHeight, 0U);
    EXPECT_EQ(Measure(390.0, 844.0, 0.0).PixelWidth, 0U);
    EXPECT_EQ(Measure(390.0, 844.0, kInfinity).PixelHeight, 0U);
    EXPECT_EQ(Measure(kMaxPixels, 844.0, 1.0).PixelWidth, std::numeric_limits<std::uint32_t>::max());
    EXPECT_EQ(Measure(kMaxPixels + 0.5, 844.0, 1.0).PixelWidth, 0U);
}

TEST(IOSWindow, CancelOnlyOneContact)
{
    TouchStream stream;
    const int finger = 0;
    const int otherFinger = 0;
    EXPECT_FALSE(stream.Accept(nullptr, Phase::kStart, 0.F, 0.F));
    const auto first = stream.Accept(&finger, Phase::kStart, 12.5F, 20.F);
    EXPECT_FALSE(stream.Accept(&finger, Phase::kStart, 12.5F, 20.F));
    const auto moved = stream.Accept(&finger, Phase::kMove, 13.F, 21.F);
    const auto second = stream.Accept(&otherFinger, Phase::kStart, 24.F, 30.F);
    const auto canceled = stream.Accept(&finger, Phase::kCancel, 13.F, 21.F);
    EXPECT_FALSE(stream.Accept(&finger, Phase::kEnd, 13.F, 21.F));
    const auto ended = stream.Accept(&otherFinger, Phase::kEnd, 24.F, 30.F);
    const auto restarted = stream.Accept(&finger, Phase::kStart, 14.F, 22.F);
    if (!first || !moved || !second || !canceled || !ended || !restarted)
    {
        FAIL() << "Expected contacts for two fingers, cancellation, and token reuse";
    }
    EXPECT_NE(first->Id, 0U);
    EXPECT_EQ(moved->Id, first->Id);
    EXPECT_NE(second->Id, first->Id);
    EXPECT_EQ(canceled->Kind, Phase::kCancel);
    EXPECT_EQ(canceled->Id, first->Id);
    EXPECT_EQ(ended->Id, second->Id);
    EXPECT_GT(restarted->Id, second->Id);
}

TEST(IOSWindow, ResetRejectsLatePackets)
{
    TouchStream stream;
    const int finger = 0;
    const auto first = stream.Accept(&finger, Phase::kStart, 1.F, 2.F);
    if (!first)
    {
        FAIL() << "Expected a start contact";
    }
    stream.Reset();
    EXPECT_FALSE(stream.Accept(&finger, Phase::kMove, 1.F, 2.F));
    EXPECT_FALSE(stream.Accept(&finger, Phase::kEnd, 1.F, 2.F));
    const auto restarted = stream.Accept(&finger, Phase::kStart, 1.F, 2.F);
    if (!restarted)
    {
        FAIL() << "Expected a new start contact after reset";
    }
    EXPECT_NE(restarted->Id, first->Id);
}
} // namespace
} // namespace pg::window::ios
