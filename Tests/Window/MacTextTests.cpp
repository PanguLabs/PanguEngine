#include "DesktopEvents.h"
#include "NativeView.h"
#include <Carbon/Carbon.h> // IWYU pragma: keep
#include <IOKit/hidsystem/IOLLEvent.h>
#include <InputEvent.h>
#include <Window.h>
#include <algorithm>
#include <gtest/gtest.h>
#include <string_view>
#include <variant>

namespace
{
using namespace pg::app::detail;
using namespace pg::input;
using namespace pg::window;
using namespace pg::window::detail;

constexpr Metrics kFocused{.Id = 1, .Focused = true};
constexpr auto kFirstSession = 1U;
constexpr auto kSecondSession = 2U;

bool IsLiveCommit(const DesktopEvent& event)
{
    const auto* text = std::get_if<DesktopTextEvent>(&event);
    return text != nullptr && !text->Session.expired() && std::holds_alternative<TextCommitEvent>(text->Sample.Payload);
}

TEST(MacText, StaleCommit)
{
    DesktopEvents events;
    ASSERT_TRUE(events.OnMessage(
        {.Sample = TextSample{.Action = TextAction::kBegin, .Session = kFirstSession}, .Actual = kFocused}));
    const TextSample commit{.Action = TextAction::kCommit, .Session = kFirstSession, .Text = "中"};
    ASSERT_TRUE(events.OnMessage({.Sample = commit, .Actual = kFocused}));
    const auto old = events.Drain();
    ASSERT_EQ(std::ranges::count_if(old, IsLiveCommit), 1);

    // 控件切换后，已取出的事件和随后到达的原生回调都应失效。
    events.OnTextInputReset(kFocused);
    ASSERT_TRUE(events.OnMessage(
        {.Sample = TextSample{.Action = TextAction::kBegin, .Session = kSecondSession}, .Actual = kFocused}));
    ASSERT_TRUE(events.OnMessage({.Sample = commit, .Actual = kFocused}));
    EXPECT_EQ(std::ranges::count_if(old, IsLiveCommit), 0);
    EXPECT_EQ(std::ranges::count_if(events.Drain(), IsLiveCommit), 0);

    ASSERT_TRUE(
        events.OnMessage({.Sample = TextSample{.Action = TextAction::kCommit, .Session = kSecondSession, .Text = "文"},
                          .Actual = kFocused}));
    EXPECT_EQ(std::ranges::count_if(events.Drain(), IsLiveCommit), 1);
}

TEST(MacText, Selection)
{
    constexpr std::u16string_view kMarked = u"中😀文";
    const auto emoji = EncodeText(kMarked, Utf16Range{.Start = 1, .Length = 2}).value_or(EncodedText{});
    EXPECT_EQ(emoji.Text, "中😀文");
    EXPECT_EQ(emoji.Anchor, 3U);
    EXPECT_EQ(emoji.Caret, 7U);

    const auto empty = EncodeText(kMarked, Utf16Range{.Start = 3, .Length = 0}).value_or(EncodedText{});
    EXPECT_EQ(empty.Anchor, 7U);
    EXPECT_EQ(empty.Caret, 7U);

    EXPECT_FALSE(EncodeText(kMarked, Utf16Range{.Start = 2, .Length = 0}));
    EXPECT_FALSE(EncodeText(kMarked, Utf16Range{.Start = 1, .Length = 1}));
    EXPECT_FALSE(EncodeText(kMarked, Utf16Range{.Start = 3, .Length = 2}));
    EXPECT_FALSE(EncodeText(kMarked, Utf16Range{.Start = 5, .Length = 0}));
}

TEST(MacText, Shortcut)
{
    DesktopEvents events;
    ASSERT_TRUE(events.OnMessage(
        {.Sample = TextSample{.Action = TextAction::kBegin, .Session = kFirstSession}, .Actual = kFocused}));
    ASSERT_TRUE(events.OnMessage(
        {.Sample =
             TextSample{.Action = TextAction::kMarked, .Session = kFirstSession, .Text = "中", .Anchor = 3, .Caret = 3},
         .Actual = kFocused}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E}, .Actual = kFocused}));
    ASSERT_TRUE(
        events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_S, .Modifiers = NX_COMMANDMASK}, .Actual = kFocused}));
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 4U);
    for (const auto index : {2U, 3U})
    {
        const auto* key = std::get_if<KeyEvent>(&std::get<Event>(batch.at(index)).Payload);
        ASSERT_NE(key, nullptr);
        EXPECT_TRUE(key->Down);
        EXPECT_TRUE(key->ConsumedByIme);
    }

    ASSERT_TRUE(events.OnMessage(
        {.Sample = TextSample{.Action = TextAction::kCancel, .Session = kFirstSession}, .Actual = kFocused}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E, .Repeat = true}, .Actual = kFocused}));
    ASSERT_TRUE(
        events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E, .Action = KeyAction::kUp}, .Actual = kFocused}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeySample{.Code = kVK_ANSI_E}, .Actual = kFocused}));
    const auto canceled = events.Drain();
    ASSERT_EQ(canceled.size(), 5U);
    const auto& preedit = std::get<DesktopTextEvent>(canceled.at(0));
    EXPECT_TRUE(std::get<TextCompositionEvent>(preedit.Sample.Payload).Text.empty());
    const auto& selection = std::get<DesktopTextEvent>(canceled.at(1));
    EXPECT_EQ(std::get<TextSelectionEvent>(selection.Sample.Payload).Caret, 0U);
    EXPECT_TRUE(std::get<KeyEvent>(std::get<Event>(canceled.at(2)).Payload).ConsumedByIme);
    EXPECT_FALSE(std::get<KeyEvent>(std::get<Event>(canceled.at(4)).Payload).ConsumedByIme);
}
} // namespace
