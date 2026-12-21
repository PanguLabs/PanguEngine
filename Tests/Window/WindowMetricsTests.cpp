#include "NativeView.h"
#include <Window.h>
#include <WindowTypes.h>
#include <gtest/gtest.h>

namespace pg::window
{
TEST(WindowMetrics, ClientUnits)
{
    const Metrics metrics = detail::MeasureClient({.Width = 1500, .Height = 900}, 144);
    EXPECT_EQ(metrics.Content, (Extent{1000, 600}));
    EXPECT_EQ(metrics.Framebuffer, (Extent{1500, 900}));
    EXPECT_FLOAT_EQ(metrics.Scale, 1.5F);
    EXPECT_EQ(detail::ClientPoint({300, 150}, metrics.Scale), (Point{200, 100}));
    EXPECT_EQ(detail::MeasureClient({}, 144).Content, Extent{});
}
} // namespace pg::window
