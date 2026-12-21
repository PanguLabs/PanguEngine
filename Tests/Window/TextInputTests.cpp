#include "DesktopEvents.h"
#include "InputEvent.h"
#include "Window.h"
#include <gtest/gtest.h>
#include <variant>
#include <winuser.h>
#ifdef PG_WINDOW_NATIVE_TEXT_TEST
#include "NativeView.h"
#include <cmath>
#include <imm.h>
#else
#include "Win32Input.h"
#include <cstddef>
#include <minwindef.h>
#endif

namespace pg::app::detail
{
namespace
{
#ifdef PG_WINDOW_NATIVE_TEXT_TEST
TEST(NativeWindow, TextTargetLifecycle)
{
    DesktopEvents events;
    window::Window window;
    ASSERT_TRUE(window.Open({}, window::Role::kEditor, events));
    auto* const handle = window::detail::BorrowNative(window).Handle;
    ASSERT_NE(handle, nullptr);
    EXPECT_EQ(ImmGetContext(handle), nullptr);
    ASSERT_TRUE(window.SetTextInput(true, {.X = 20, .Y = 30}, 10));
    auto* context = ImmGetContext(handle);
    ASSERT_NE(context, nullptr);
    CANDIDATEFORM candidate{};
    const auto positioned = ImmGetCandidateWindow(context, 0, &candidate);
    ImmReleaseContext(handle, context);
    ASSERT_NE(positioned, 0);
    EXPECT_EQ(candidate.dwStyle, CFS_EXCLUDE);
    EXPECT_EQ(candidate.ptCurrentPos.x, std::lround(20.F * window.Current().Scale));
    EXPECT_EQ(candidate.rcArea.bottom, std::lround(40.F * window.Current().Scale));
    SendMessageW(handle, WM_CHAR, L'中', 1);
    SendMessageW(handle, WM_IME_CHAR, L'中', 1);
    SendMessageW(handle, WM_CHAR, L'中', 1);
    SendMessageW(handle, WM_CHAR, 0xd83d, 1);
    ASSERT_TRUE(window.SetTextInput(false, {}, 0));
    EXPECT_EQ(ImmGetContext(handle), nullptr);
    SendMessageW(handle, WM_CHAR, 'E', 1);
    ASSERT_TRUE(window.SetTextInput(true, {}, 1));
    SendMessageW(handle, WM_CHAR, 0xde00, 1);
    ASSERT_TRUE(window.Pump());
    unsigned commits = 0;
    for (const auto& item : events.Drain())
    {
        if (const auto* event = std::get_if<input::Event>(&item))
        {
            if (const auto* commit = std::get_if<input::TextCommitEvent>(&event->Payload))
            {
                EXPECT_EQ(commit->Text, "中");
                ++commits;
            }
        }
    }
    EXPECT_EQ(commits, 2U);
}
#else
TEST(DesktopText, CharacterRepeatCount)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 7};
    const auto send = [&](WPARAM unit, LPARAM keyData)
    {
        ASSERT_TRUE(TranslateMessageInput({.Id = WM_CHAR, .WParam = unit, .LParam = keyData, .TextEnabled = true},
                                          metrics, events));
    };
    send(L'a', 0x001e0003);
    const auto ascii = events.Drain();
    ASSERT_EQ(ascii.size(), 1U);
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(ascii.front()).Payload).Text, "aaa");

    send(0xd83d, 2);
    EXPECT_TRUE(events.Drain().empty());
    send(0xde00, 2);
    const auto supplementary = events.Drain();
    ASSERT_EQ(supplementary.size(), 1U);
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(supplementary.front()).Payload).Text, "😀😀");

    send(0xd83d, 3);
    send(0xde00, 1);
    send(0xde00, 2);
    const auto split = events.Drain();
    ASSERT_EQ(split.size(), 2U);
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(split.front()).Payload).Text, "😀");
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(split.back()).Payload).Text, "😀😀");
}

TEST(DesktopText, CompositionExactlyOnce)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 17};
    auto const send = [&](UINT id, WPARAM value = 0, LPARAM flags = 0)
    {
        EXPECT_TRUE(
            TranslateMessageInput({.Id = id, .WParam = value, .LParam = flags, .TextEnabled = true}, metrics, events));
    };
    send(WM_IME_STARTCOMPOSITION);
    ASSERT_TRUE(ApplyComposition({.Preedit = L"中😀", .Cursor = 3}, metrics, events));
    send(WM_KEYDOWN, 'E', 0x12U << 16U);
    send(WM_KEYDOWN, VK_ESCAPE, 1U << 16U);
    ASSERT_TRUE(ApplyComposition({.Result = L"中😀"}, metrics, events));
    send(WM_IME_CHAR, L'中');
    send(WM_CHAR, L'中');
    send(WM_KEYDOWN, 'A', 0x1eU << 16U);
    send(WM_IME_ENDCOMPOSITION);
    send(WM_KEYUP, VK_ESCAPE, 1U << 16U);
    const auto batch = events.Drain();
    size_t commits = 0;
    size_t keys = 0;
    bool selected = false;
    for (const auto& item : batch)
    {
        const auto& payload = std::get<input::Event>(item).Payload;
        if (const auto* selection = std::get_if<input::TextSelectionEvent>(&payload);
            (selection != nullptr) && selection->Caret != 0)
        {
            EXPECT_EQ(selection->Caret, 7U);
            selected = true;
        }
        if (const auto* commit = std::get_if<input::TextCommitEvent>(&payload))
        {
            EXPECT_EQ(commit->Text, "中😀");
            ++commits;
        }
        if (const auto* key = std::get_if<input::KeyEvent>(&payload))
        {
            EXPECT_TRUE(key->ConsumedByIme);
            ++keys;
        }
    }
    EXPECT_TRUE(selected);
    EXPECT_EQ(keys, 4U);
    EXPECT_EQ(commits, 1U);
}
TEST(DesktopText, TwoEqualCommitsAndCancel)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 7};
    auto const send = [&](UINT id, WPARAM unit = 0)
    { ASSERT_TRUE(TranslateMessageInput({.Id = id, .WParam = unit, .TextEnabled = true}, metrics, events)); };
    for (int i = 0; i < 2; ++i)
    {
        send(WM_IME_STARTCOMPOSITION);
        ASSERT_TRUE(ApplyComposition({.Result = L"中"}, metrics, events));
        send(WM_IME_ENDCOMPOSITION);
    }
    send(WM_IME_STARTCOMPOSITION);
    ASSERT_TRUE(ApplyComposition({.Preedit = L"未", .Cursor = 1}, metrics, events));
    send(WM_IME_COMPOSITION);
    send(WM_CHAR, 0xd83d);
    send(WM_KILLFOCUS);
    send(WM_CHAR, 0xde00);
    send(WM_CHAR, 0xd83d);
    events.OnTextInputReset(metrics);
    send(WM_CHAR, 0xde00);
    unsigned commits = 0;
    std::string preedit;
    for (const auto& item : events.Drain())
    {
        const auto& payload = std::get<input::Event>(item).Payload;
        if (const auto* commit = std::get_if<input::TextCommitEvent>(&payload))
        {
            EXPECT_EQ(commit->Text, "中");
            ++commits;
        }
        if (const auto* composition = std::get_if<input::TextCompositionEvent>(&payload))
        {
            preedit = composition->Text;
        }
    }
    EXPECT_EQ(commits, 2U);
    EXPECT_TRUE(preedit.empty());
    send(WM_CHAR, 0xd83d);
    send(WM_CHAR, 0xde00);
    const auto ordinary = events.Drain();
    ASSERT_EQ(ordinary.size(), 1U);
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(ordinary.front()).Payload).Text, "😀");
}
#endif
} // namespace
} // namespace pg::app::detail
