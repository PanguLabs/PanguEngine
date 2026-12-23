#include "DesktopEvents.h"
#include "NativeView.h"
#include "TextInput.h"
#include "WindowState.h"
#include <InputEvent.h>
#include <Window.h>
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <linux/input-event-codes.h>
#include <variant> // IWYU pragma: keep

namespace pg::app::detail
{
namespace
{
using namespace window::detail;

TEST(WaylandText, Batch)
{
    constexpr window::Metrics kMetrics{.Id = 17};
    DesktopEvents events;
    TextInputBatch batch;
    const auto payload = [](const DesktopEvent& event) -> const input::EventPayload&
    { return std::get<DesktopTextEvent>(event).Sample.Payload; };
    const auto flush = [&](std::uint32_t serial)
    {
        if (const auto done = batch.Done(serial))
        {
            EXPECT_TRUE(events.OnMessage({.Text = &*done, .Actual = kMetrics}));
        }
        return events.Drain();
    };

    EXPECT_TRUE(events.OnMessage({.Sample = KeyboardEnter{}, .Actual = kMetrics}));
    EXPECT_TRUE(events.OnWindow({.Actual = kMetrics, .Kind = window::EventKind::kFocusGained, .Timestamp = {}}));
    static_cast<void>(events.Drain());
    batch.Begin();
    batch.CommitState();
    batch.Preedit("中文", 0, 3);
    EXPECT_TRUE(events.Drain().empty());
    const auto preview = flush(1);
    ASSERT_EQ(preview.size(), 2U);
    EXPECT_EQ(std::get<input::TextCompositionEvent>(payload(preview.at(0))).Text, "中文");
    const auto selected = std::get<input::TextSelectionEvent>(payload(preview.at(1)));
    EXPECT_EQ(selected.Anchor, 0U);
    EXPECT_EQ(selected.Caret, 3U);
    for (const auto key : std::array{KEY_E, KEY_ESC, KEY_LEFTCTRL, KEY_S})
    {
        for (const bool down : {true, false})
        {
            EXPECT_TRUE(events.OnMessage(
                {.Sample = KeyboardKey{.Code = static_cast<unsigned>(key), .Down = down}, .Actual = kMetrics}));
        }
    }
    EXPECT_TRUE(events.Drain().empty());

    batch.CommitText("中文");
    batch.Preedit(nullptr, 0, 0);
    const auto committed = flush(1);
    ASSERT_EQ(committed.size(), 3U);
    EXPECT_TRUE(std::get<input::TextCompositionEvent>(payload(committed.at(0))).Text.empty());
    EXPECT_EQ(std::get<input::TextCommitEvent>(payload(committed.at(2))).Text, "中文");
    EXPECT_TRUE(flush(1).empty());

    batch.Preedit("中文", -1, -1);
    const auto hidden = flush(1);
    ASSERT_EQ(hidden.size(), 2U);
    const auto cursor = std::get<input::TextSelectionEvent>(payload(hidden.at(1)));
    EXPECT_EQ(cursor.Anchor, cursor.Caret);
    batch.Preedit("中文", 1, 3);
    EXPECT_TRUE(flush(1).empty());
    batch.CommitText("旧提交");
    batch.Reset();
    EXPECT_TRUE(events.OnMessage({.Sample = KeyboardLeave{}, .Actual = kMetrics}));
    ASSERT_EQ(events.Drain().size(), 2U);
    batch.Begin();
    batch.CommitState();
    batch.CommitText("迟到提交");
    EXPECT_TRUE(flush(1).empty());
    EXPECT_TRUE(flush(2).empty());

    WindowState window;
    EXPECT_EQ(window.ConfigureTextInput(true, {}, 0.F), Fail(Failure::kTextInputUnavailable));
    EXPECT_FALSE(window.Text.Batch.Active());
    EXPECT_TRUE(window.ConfigureTextInput(false, {}, 0.F));
}

TEST(WaylandText, UpdatesPreeditWithGnomeMixedOffsets)
{
    TextInputBatch batch;
    batch.Begin();
    batch.CommitState();

    batch.Preedit("中巍峨", 9, 3);
    const auto reverse = batch.Done(1);
    if (!reverse)
    {
        FAIL() << "有效反向字节选区未接收";
    }
    EXPECT_EQ(reverse->Preedit, "中巍峨");
    EXPECT_EQ(reverse->Anchor, 9U);
    EXPECT_EQ(reverse->Caret, 3U);

    batch.Preedit("中文", 6, 2);
    const auto updated = batch.Done(1);
    if (!updated)
    {
        FAIL() << "两个码点的混合偏移预编辑未接收";
    }
    EXPECT_EQ(updated->Preedit, "中文");
    EXPECT_EQ(updated->Anchor, 6U);
    EXPECT_EQ(updated->Caret, 6U);

    batch.Preedit("中", 3, 1);
    const auto single = batch.Done(1);
    if (!single)
    {
        FAIL() << "单个码点的混合偏移预编辑未接收";
    }
    EXPECT_EQ(single->Preedit, "中");
    EXPECT_EQ(single->Anchor, 3U);
    EXPECT_EQ(single->Caret, 3U);
}

TEST(WaylandText, RejectsOtherMalformedPreedit)
{
    TextInputBatch batch;
    batch.Begin();
    batch.CommitState();

    batch.Preedit("中文", 6, 1);
    batch.CommitText("中文");
    EXPECT_FALSE(batch.Done(1));
    batch.Preedit("中文", 3, 2);
    EXPECT_FALSE(batch.Done(1));
    batch.Preedit("中文", 2, 6);
    EXPECT_FALSE(batch.Done(1));
    batch.Preedit("\xFF", 1, 1);
    EXPECT_FALSE(batch.Done(1));
}

TEST(WaylandText, RevokesDrainedCommitOnFocusChange)
{
    constexpr window::Metrics kMetrics{.Id = 31};
    DesktopEvents events;
    const auto focus = [&]
    {
        EXPECT_TRUE(events.OnMessage({.Sample = KeyboardEnter{}, .Actual = kMetrics}));
        EXPECT_TRUE(events.OnWindow({.Actual = kMetrics, .Kind = window::EventKind::kFocusGained, .Timestamp = {}}));
        static_cast<void>(events.Drain());
    };
    focus();
    TextInputBatch text;
    text.Begin();
    text.CommitState();
    text.CommitText("旧提交");
    const auto first = text.Done(1);
    if (!first)
    {
        FAIL() << "旧焦点内产生的有效批次未接收";
    }
    ASSERT_TRUE(events.OnMessage({.Text = &*first, .Actual = kMetrics}));
    const auto before = events.Drain();
    ASSERT_EQ(before.size(), 1U);
    const auto& stale = std::get<DesktopTextEvent>(before.front());
    EXPECT_FALSE(stale.Session.expired());

    text.Reset();
    ASSERT_TRUE(events.OnMessage({.Sample = KeyboardLeave{}, .Actual = kMetrics}));
    focus();
    text.Begin();
    text.CommitState();
    text.CommitText("迟到提交");
    EXPECT_FALSE(text.Done(1));
    EXPECT_TRUE(stale.Session.expired());
    text.CommitText("新提交");
    const auto next = text.Done(2);
    if (!next)
    {
        FAIL() << "新焦点内产生的有效批次未接收";
    }
    ASSERT_TRUE(events.OnMessage({.Text = &*next, .Actual = kMetrics}));
    const auto after = events.Drain();
    ASSERT_EQ(after.size(), 1U);
    const auto& current = std::get<DesktopTextEvent>(after.front());
    EXPECT_FALSE(current.Session.expired());
    EXPECT_EQ(std::get<input::TextCommitEvent>(current.Sample.Payload).Text, "新提交");
}
} // namespace
} // namespace pg::app::detail
