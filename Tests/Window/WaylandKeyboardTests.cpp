#include "DesktopEvents.h"
#include "NativeView.h"
#include <InputEvent.h>
#include <Window.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <gtest/gtest.h>
#include <iterator>
#include <linux/input-event-codes.h>
#include <memory>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <variant> // IWYU pragma: keep
#include <wayland-client-protocol.h>
#include <xkbcommon/xkbcommon.h>

namespace pg::app::detail
{
namespace
{
using namespace window::detail;

[[nodiscard]] std::string MakeKeymap(const char* layout)
{
    const std::unique_ptr<xkb_context, decltype(&xkb_context_unref)> context{xkb_context_new(XKB_CONTEXT_NO_FLAGS),
                                                                             xkb_context_unref};
    xkb_rule_names names{};
    names.layout = layout;
    const std::unique_ptr<xkb_keymap, decltype(&xkb_keymap_unref)> keymap{
        xkb_keymap_new_from_names(context.get(), &names, XKB_KEYMAP_COMPILE_NO_FLAGS), xkb_keymap_unref};
    const std::unique_ptr<char, decltype(&std::free)> text{
        keymap ? xkb_keymap_get_as_string(keymap.get(), XKB_KEYMAP_FORMAT_TEXT_V1) : nullptr, std::free};
    return text ? text.get() : "";
}

TEST(WaylandKeyboard, KeymapFileOwnership)
{
    const auto verify = [](std::uint32_t format, std::uint32_t announcedSize, std::string_view expected)
    {
        constexpr std::array kContents{'m', 'a', 'p', '\0'};
        const int fd = memfd_create("PanguWaylandKeymap", MFD_CLOEXEC);
        ASSERT_GE(fd, 0);
        EXPECT_EQ(write(fd, kContents.data(), kContents.size()), std::ssize(kContents));
        const auto received = ReadKeyboardKeymap(format, fd, announcedSize);
        EXPECT_EQ(received, expected);
        // fcntl 使用可变参数签名，F_GETFD 只接受 fd 和命令。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
        EXPECT_EQ(fcntl(fd, F_GETFD), -1);
        EXPECT_EQ(errno, EBADF);
    };
    verify(WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, 4, "map");
    verify(WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, 5, "");
    verify(WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, 3, "");
    verify(WL_KEYBOARD_KEYMAP_FORMAT_NO_KEYMAP, 4, "");
}

TEST(WaylandText, ForwardedKeysAndImeHaveDistinctText)
{
    DesktopEvents events;
    constexpr window::Metrics kMetrics{.Id = 17};
    const auto keymap = MakeKeymap("us");
    ASSERT_FALSE(keymap.empty());
    ASSERT_TRUE(events.OnMessage({.Sample = KeyboardKeymap{keymap}, .Actual = kMetrics}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeyboardEnter{}, .Actual = kMetrics}));
    ASSERT_TRUE(events.OnWindow({.Actual = kMetrics, .Kind = window::EventKind::kFocusGained, .Timestamp = {}}));
    static_cast<void>(events.Drain());

    const TextBatch ime{.Preedit = {}, .Commit = "中"};
    ASSERT_TRUE(events.OnMessage({.Text = &ime, .Actual = kMetrics}));
    ASSERT_TRUE(events.OnMessage({.Sample = KeyboardKey{.Code = KEY_E, .Down = true}, .Actual = kMetrics}));
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 3U);
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<DesktopTextEvent>(batch.front()).Sample.Payload).Text, "中");
    EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(batch.back()).Payload).Text, "e");
    ASSERT_TRUE(events.OnMessage({.Sample = KeyboardKey{.Code = KEY_E}, .Actual = kMetrics}));
    ASSERT_EQ(events.Drain().size(), 1U);
}

TEST(WaylandKeyboard, KeypadPhysicalUsages)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 17};
    const auto keymap = MakeKeymap("us");
    ASSERT_FALSE(keymap.empty());
    ASSERT_TRUE(events.OnMessage({.Seat = 12, .Sample = KeyboardKeymap{keymap}, .Actual = metrics}));
    ASSERT_TRUE(events.OnMessage({.Seat = 12, .Sample = KeyboardEnter{}, .Actual = metrics}));
    ASSERT_TRUE(events.OnWindow(
        {.NativeGeneration = metrics.Id, .Actual = metrics, .Kind = window::EventKind::kFocusGained, .Timestamp = {}}));
    ASSERT_EQ(events.Drain().size(), 1U);
    struct Usage
    {
        std::uint32_t Evdev;
        std::uint16_t Hid;
    };
    constexpr auto kUsages = std::to_array<Usage>({
        {.Evdev = KEY_ENTER, .Hid = 0x28},   {.Evdev = KEY_NUMLOCK, .Hid = 0x53},
        {.Evdev = KEY_KPSLASH, .Hid = 0x54}, {.Evdev = KEY_KPASTERISK, .Hid = 0x55},
        {.Evdev = KEY_KPMINUS, .Hid = 0x56}, {.Evdev = KEY_KPPLUS, .Hid = 0x57},
        {.Evdev = KEY_KPENTER, .Hid = 0x58}, {.Evdev = KEY_KP1, .Hid = 0x59},
        {.Evdev = KEY_KP2, .Hid = 0x5a},     {.Evdev = KEY_KP3, .Hid = 0x5b},
        {.Evdev = KEY_KP4, .Hid = 0x5c},     {.Evdev = KEY_KP5, .Hid = 0x5d},
        {.Evdev = KEY_KP6, .Hid = 0x5e},     {.Evdev = KEY_KP7, .Hid = 0x5f},
        {.Evdev = KEY_KP8, .Hid = 0x60},     {.Evdev = KEY_KP9, .Hid = 0x61},
        {.Evdev = KEY_KP0, .Hid = 0x62},     {.Evdev = KEY_KPDOT, .Hid = 0x63},
        {.Evdev = KEY_KPEQUAL, .Hid = 0x67}, {.Evdev = KEY_KPCOMMA, .Hid = 0x85},
    });
    for (const auto& usage : kUsages)
    {
        SCOPED_TRACE(usage.Evdev);
        for (const bool down : {true, false})
        {
            ASSERT_TRUE(events.OnMessage(
                {.Seat = 12, .Sample = KeyboardKey{.Code = usage.Evdev, .Down = down}, .Actual = metrics}));
            const auto batch = events.Drain();
            ASSERT_FALSE(batch.empty());
            EXPECT_LE(batch.size(), down ? 2U : 1U);
            const auto& key = std::get<input::KeyEvent>(std::get<input::Event>(batch.front()).Payload);
            EXPECT_EQ(std::to_underlying(key.Physical), usage.Hid);
            EXPECT_EQ(key.Down, down);
            if (usage.Evdev == KEY_ENTER || usage.Evdev == KEY_KPENTER)
            {
                EXPECT_EQ(key.Logical, input::LogicalKey{input::NamedKey::kEnter});
            }
        }
    }
}

TEST(WaylandKeyboard, LayoutAndFocus)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 17};
    const auto start = KeyboardClock::time_point{};
    const auto send = [&](KeyboardSample sample, KeyboardClock::time_point time = {})
    {
        EXPECT_TRUE(events.OnMessage({.Seat = 12,
                                      .Capabilities = WL_SEAT_CAPABILITY_KEYBOARD,
                                      .Sample = sample,
                                      .Actual = metrics,
                                      .Time = time}));
    };
    const auto focus = [&](window::EventKind kind)
    {
        EXPECT_TRUE(
            events.OnWindow({.NativeGeneration = metrics.Id, .Actual = metrics, .Kind = kind, .Timestamp = {}}));
    };
    const auto expectKey = [&](char32_t logical, bool repeat, bool text)
    {
        const auto batch = events.Drain();
        ASSERT_EQ(batch.size(), text ? 2U : 1U);
        const auto& input = std::get<input::Event>(batch.front());
        EXPECT_EQ(input.WindowId, metrics.Id);
        const auto& key = std::get<input::KeyEvent>(input.Payload);
        EXPECT_EQ(key.Physical, input::PhysicalKey::kQ);
        EXPECT_EQ(key.Logical, input::LogicalKey{logical});
        EXPECT_TRUE(key.Down);
        EXPECT_EQ(key.Repeat, repeat);
        if (text)
        {
            EXPECT_EQ(std::get<input::TextCommitEvent>(std::get<input::Event>(batch.back()).Payload).Text,
                      std::string(1, static_cast<char>(logical)));
        }
    };

    const auto us = MakeKeymap("us");
    const auto fr = MakeKeymap("fr");
    ASSERT_FALSE(us.empty());
    ASSERT_FALSE(fr.empty());
    send(KeyboardKeymap{us});
    const std::array held{static_cast<std::uint32_t>(KEY_Q)};
    send(KeyboardEnter{held});
    focus(window::EventKind::kFocusGained);
    ASSERT_EQ(events.Drain().size(), 1U);
    send(KeyboardRepeat{.Rate = 20, .Delay = 100});
    send(KeyboardKey{.Code = KEY_Q, .Down = true});
    send(KeyboardTick{}, start + std::chrono::seconds{1});
    send(KeyboardKey{.Code = KEY_Q, .Down = false});
    EXPECT_TRUE(events.Drain().empty());
    send(KeyboardKey{.Code = KEY_Q, .Down = true});
    expectKey(U'q', false, true);
    EXPECT_EQ(events.NextKeyboardRepeat(), start + std::chrono::milliseconds{100});
    send(KeyboardTick{}, start + std::chrono::milliseconds{99});
    EXPECT_TRUE(events.Drain().empty());
    send(KeyboardTick{}, start + std::chrono::milliseconds{100});
    expectKey(U'q', true, true);

    focus(window::EventKind::kFocusLost);
    send(KeyboardKey{.Code = KEY_W, .Down = true});
    focus(window::EventKind::kMinimized);
    focus(window::EventKind::kRestored);
    send(KeyboardTick{}, start + std::chrono::seconds{1});
    EXPECT_FALSE(events.NextKeyboardRepeat());
    const auto lost = events.Drain();
    ASSERT_EQ(lost.size(), 3U);
    EXPECT_EQ(std::get<window::WindowEvent>(lost.front()).Kind, window::EventKind::kFocusLost);

    send(KeyboardLeave{});
    send(KeyboardKeymap{"invalid"});
    send(KeyboardEnter{});
    focus(window::EventKind::kFocusGained);
    ASSERT_EQ(events.Drain().size(), 1U);
    send(KeyboardKey{.Code = KEY_Q, .Down = true});
    expectKey(U'q', false, true);
    send(KeyboardKey{.Code = KEY_Q, .Down = false});
    ASSERT_EQ(events.Drain().size(), 1U);
    send(KeyboardKeymap{fr});
    send(KeyboardKey{.Code = KEY_Q, .Down = true});
    expectKey(U'a', false, true);
    send(KeyboardModifiers{.Depressed = 1});
    send(KeyboardTick{}, start + std::chrono::milliseconds{100});
    expectKey(U'A', true, true);

    // 先最小化且座席焦点未移走时，暂停取消重复，释放仍可清除 Input 的共享键态。
    focus(window::EventKind::kMinimized);
    send(KeyboardKey{.Code = KEY_W, .Down = true});
    send(KeyboardKey{.Code = KEY_Q, .Down = false});
    send(KeyboardTick{}, start + std::chrono::seconds{1});
    focus(window::EventKind::kRestored);
    send(KeyboardKey{.Code = KEY_W, .Down = true});
    send(KeyboardKey{.Code = KEY_W, .Down = false});
    const auto paused = events.Drain();
    ASSERT_EQ(paused.size(), 3U);
    EXPECT_EQ(std::get<window::WindowEvent>(paused.front()).Kind, window::EventKind::kMinimized);
    EXPECT_FALSE(std::get<input::KeyEvent>(std::get<input::Event>(paused.at(1)).Payload).Down);
    EXPECT_EQ(std::get<window::WindowEvent>(paused.back()).Kind, window::EventKind::kRestored);

    send(KeyboardLeave{});
    send(KeyboardEnter{});
    focus(window::EventKind::kFocusGained);
    ASSERT_EQ(events.Drain().size(), 1U);
    send(KeyboardKey{.Code = KEY_Q, .Down = true});
    expectKey(U'a', false, true);
    ASSERT_EQ(events.NextKeyboardRepeat(), start + std::chrono::milliseconds{100});
    ASSERT_TRUE(events.OnMessage({.Seat = 12, .Actual = metrics}));
    ASSERT_FALSE(events.NextKeyboardRepeat());
    send(KeyboardKey{.Code = KEY_W, .Down = true});
    send(KeyboardTick{}, start + std::chrono::seconds{1});
    EXPECT_FALSE(events.NextKeyboardRepeat());
    EXPECT_TRUE(events.Drain().empty());
}
} // namespace
} // namespace pg::app::detail
