#include <AndroidWindow.h>
#include <array>
#include <gtest/gtest.h>
#include <limits>
#include <vector>

namespace pg::window::android
{
namespace
{
TEST(AndroidTouch, IndexIsNotIdentity)
{
    TouchStream stream;
    std::vector<Contact> out;
    constexpr std::array kFirst{Point{.Id = 7, .X = 100.F, .Y = 50.F}};
    constexpr std::array kTwo{kFirst.front(), Point{.Id = 3, .X = 110.F, .Y = 55.F}};
    constexpr std::array kMoved{Point{.Id = 3, .X = 120.F, .Y = 60.F}};
    constexpr std::array kNew{kMoved.front(), Point{.Id = 9, .X = 130.F, .Y = 65.F}};
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerDown, .Index = 1, .Points = kTwo}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerUp, .Index = 0, .Points = kTwo}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kMoved}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerDown, .Index = 1, .Points = kNew}, 2.F, out));
    std::vector<int> ids;
    std::vector<Phase> phases;
    for (const auto& contact : out)
    {
        ids.push_back(contact.Id);
        phases.push_back(contact.Kind);
    }
    EXPECT_EQ(ids, (std::vector<int>{7, 3, 7, 3, 9}));
    EXPECT_EQ(phases, (std::vector{Phase::kStart, Phase::kStart, Phase::kEnd, Phase::kMove, Phase::kStart}));
    ASSERT_EQ(out.size(), 5U);
    const auto& moved = out.at(3);
    EXPECT_FLOAT_EQ(moved.X, 60.F);
    EXPECT_FLOAT_EQ(moved.Y, 30.F);
}

TEST(AndroidTouch, CancelAll)
{
    TouchStream stream;
    std::vector<Contact> out;
    constexpr std::array kFirst{Point{.Id = 3, .X = 100.F, .Y = 50.F}};
    constexpr std::array kTwo{kFirst.front(), Point{.Id = 9, .X = 110.F, .Y = 55.F}};
    constexpr std::array kMove{Point{.Id = 9, .X = 120.F, .Y = 60.F}, Point{.Id = 3, .X = 80.F, .Y = 40.F}};
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 2, .Kind = Action::kDown, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerDown, .Index = 1, .Points = kTwo}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kMove}, 2.F, out));
    out.clear();
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kCancel, .Index = 0, .Points = {}}, 2.F, out));
    std::vector<int> canceledIds;
    for (const auto& contact : out)
    {
        EXPECT_EQ(contact.Device, 1);
        EXPECT_EQ(contact.Kind, Phase::kCancel);
        canceledIds.push_back(contact.Id);
    }
    EXPECT_EQ(canceledIds, (std::vector<int>{3, 9}));
    ASSERT_EQ(out.size(), 2U);
    EXPECT_FLOAT_EQ(out.front().X, 40.F);
    EXPECT_FLOAT_EQ(out.back().Y, 30.F);
    out.clear();
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_TRUE(out.empty());
    ASSERT_TRUE(stream.Accept({.Device = 2, .Kind = Action::kUp, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out.front().Device, 2);
    EXPECT_EQ(out.front().Kind, Phase::kEnd);
}

TEST(AndroidTouch, CancelUsesLatestEdgeSample)
{
    constexpr std::array kFirst{Point{.Id = 7, .X = 100.F, .Y = 50.F}};
    constexpr std::array kTwo{Point{.Id = 7, .X = 120.F, .Y = 60.F}, Point{.Id = 3, .X = 110.F, .Y = 55.F}};
    constexpr std::array kRaised{Point{.Id = 7, .X = 140.F, .Y = 80.F}, kTwo.back()};
    for (const bool raiseSecond : {false, true})
    {
        TouchStream stream;
        std::vector<Contact> out;
        ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Points = kFirst}, 2.F, out));
        ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerDown, .Index = 1, .Points = kTwo}, 2.F, out));
        ASSERT_EQ(out.size(), 2U);
        if (raiseSecond)
        {
            ASSERT_TRUE(
                stream.Accept({.Device = 1, .Kind = Action::kPointerUp, .Index = 1, .Points = kRaised}, 2.F, out));
            ASSERT_EQ(out.size(), 3U);
        }
        out.clear();
        ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kCancel, .Points = {}}, 2.F, out));
        ASSERT_EQ(out.size(), raiseSecond ? 1U : 2U);
        EXPECT_EQ(out.front().Id, 7);
        EXPECT_EQ(out.front().Kind, Phase::kCancel);
        EXPECT_FLOAT_EQ(out.front().X, raiseSecond ? 70.F : 60.F);
        EXPECT_FLOAT_EQ(out.front().Y, raiseSecond ? 40.F : 30.F);
    }
}

TEST(AndroidTouch, BadIndexIsAtomic)
{
    TouchStream stream;
    std::vector<Contact> rejectedEvents;
    constexpr std::array kFirst{Point{.Id = 3, .X = 100.F, .Y = 50.F}};
    constexpr std::array kChanged{Point{.Id = 3, .X = 110.F, .Y = 55.F}};
    constexpr std::array kDuplicate{kChanged.front(), kFirst.front()};
    constexpr std::array kBadCoordinate{
        kChanged.front(),
        Point{.Id = 9, .X = 120.F, .Y = std::numeric_limits<float>::infinity()},
    };
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Index = 0, .Points = kFirst}, 2.F, rejectedEvents));
    rejectedEvents.clear();
    const auto invalid =
        stream.Accept({.Device = 1, .Kind = Action::kPointerUp, .Index = 1, .Points = kChanged}, 2.F, rejectedEvents);
    EXPECT_FALSE(invalid);
    EXPECT_FALSE(
        stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kDuplicate}, 2.F, rejectedEvents));
    EXPECT_FALSE(
        stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kBadCoordinate}, 2.F, rejectedEvents));
    EXPECT_TRUE(rejectedEvents.empty());
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kCancel, .Index = 0, .Points = {}}, 2.F, rejectedEvents));
    ASSERT_EQ(rejectedEvents.size(), 1U);
    EXPECT_EQ(rejectedEvents.front().Id, 3);
    EXPECT_FLOAT_EQ(rejectedEvents.front().X, 50.F);
}

TEST(AndroidTouch, SingleCancelAndReset)
{
    TouchStream stream;
    std::vector<Contact> out;
    constexpr std::array kFirst{Point{.Id = 7, .X = 100.F, .Y = 50.F}};
    constexpr std::array kTwo{kFirst.front(), Point{.Id = 3, .X = 110.F, .Y = 55.F}};
    constexpr std::array kCanceled{Point{.Id = 7, .X = 120.F, .Y = 60.F}, kTwo.back()};
    constexpr std::array kRemaining{kTwo.back()};
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerDown, .Index = 1, .Points = kTwo}, 2.F, out));
    out.clear();
    ASSERT_TRUE(stream.Accept(
        {.Device = 1, .Kind = Action::kPointerUp, .Index = 0, .Points = kCanceled, .Canceled = true}, 2.F, out));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kRemaining}, 2.F, out));
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out.front().Id, 7);
    EXPECT_EQ(out.front().Kind, Phase::kCancel);
    EXPECT_FLOAT_EQ(out.front().X, 50.F);
    EXPECT_EQ(out.back().Id, 3);
    EXPECT_EQ(out.back().Kind, Phase::kMove);

    stream.Reset();
    out.clear();
    EXPECT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kMove, .Index = 0, .Points = kRemaining}, 2.F, out));
    EXPECT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kUp, .Index = 0, .Points = kRemaining}, 2.F, out));
    EXPECT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kPointerDown, .Index = 1, .Points = kTwo}, 2.F, out));
    EXPECT_TRUE(out.empty());
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Index = 0, .Points = kFirst}, 2.F, out));
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out.front().Kind, Phase::kStart);
}
} // namespace
} // namespace pg::window::android
