#include "DesktopEvents.h"
#include "InputEvent.h"
#include "NativeView.h"
#include "Win32Input.h"
#include "Window.h"
#include <cstddef>
#include <gtest/gtest.h>
#include <minwindef.h>
#include <winuser.h>

namespace pg::app::detail
{
namespace
{
TEST(DesktopKeys, PhysicalAndLogical)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 19};
    auto const key = [&](UINT id, UINT scan, bool extended, bool repeat)
    {
        const window::detail::NativeMessage message{
            .Id = id,
            .LParam = static_cast<LPARAM>(scan << 16U | (extended ? 1U << 24U : 0U) | (repeat ? 1U << 30U : 0U)),
        };
        AppendKey(message, metrics, U'é', events);
        auto batch = events.Drain();
        EXPECT_EQ(batch.size(), 1U);
        const auto& event = std::get<input::Event>(batch.at(0));
        EXPECT_EQ(event.WindowId, 19U);
        EXPECT_EQ(event.DeviceId, 1U);
        EXPECT_EQ(event.Sequence, 0U);
        return std::get<input::KeyEvent>(event.Payload);
    };
    const auto down = key(WM_KEYDOWN, 0x12, false, false);
    EXPECT_EQ(down.Physical, input::PhysicalKey::kE);
    EXPECT_EQ(std::get<char32_t>(down.Logical), U'é');
    EXPECT_TRUE(down.Down);
    EXPECT_TRUE(key(WM_KEYDOWN, 0x12, false, true).Repeat);
    EXPECT_FALSE(key(WM_KEYUP, 0x12, false, true).Down);
    EXPECT_EQ(key(WM_KEYDOWN, 0x1D, false, false).Physical, input::PhysicalKey::kLeftControl);
    EXPECT_EQ(key(WM_KEYDOWN, 0x1D, true, false).Physical, input::PhysicalKey::kRightControl);
    EXPECT_EQ(key(WM_SYSKEYDOWN, 0x38, true, false).Physical, input::PhysicalKey::kRightAlt);
    EXPECT_EQ(key(WM_SYSKEYUP, 0x38, false, true).Physical, input::PhysicalKey::kLeftAlt);
    EXPECT_EQ(key(WM_KEYDOWN, 0x48, true, false).Physical, input::PhysicalKey::kUp);
    EXPECT_EQ(key(WM_KEYDOWN, 0xFF, false, false).Physical, input::PhysicalKey::kUnknown);
}

TEST(DesktopPointer, LogicalAndRaw)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 11, .Scale = 1.5F};
    const auto send = [&](UINT id, WPARAM value, LPARAM position, LPARAM extra = 0)
    {
        EXPECT_TRUE(TranslateMessageInput({.Id = id, .WParam = value, .LParam = position, .ExtraInfo = extra}, metrics,
                                          events));
    };
    send(WM_MOUSEMOVE, 0, MAKELPARAM(300, -150));
    RAWMOUSE mouse{};
    mouse.lLastX = 300;
    mouse.lLastY = -19;
    AppendRawMouse(mouse, metrics, events);
    mouse.usFlags = MOUSE_MOVE_ABSOLUTE;
    AppendRawMouse(mouse, metrics, events);
    mouse.usFlags = MOUSE_MOVE_RELATIVE;
    mouse.ulExtraInformation = 0xff515780U;
    AppendRawMouse(mouse, metrics, events);
    send(WM_MOUSEMOVE, 0, 0, 0xFF515780);
    send(WM_MOUSEWHEEL, MAKEWPARAM(0, -60), 0);
    send(WM_MOUSEHWHEEL, MAKEWPARAM(0, 60), 0);
    send(WM_LBUTTONDOWN, 0, 0);
    send(WM_MBUTTONUP, 0, 0);
    send(WM_RBUTTONDOWN, 0, 0);
    send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), 0);
    send(WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON2), 0);
    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 9U);
    const auto payload = [&](size_t index) -> const input::EventPayload&
    {
        const auto& event = std::get<input::Event>(batch.at(index));
        EXPECT_EQ(event.DeviceId, 2U);
        EXPECT_EQ(event.WindowId, 11U);
        return event.Payload;
    };
    const auto position = std::get<input::MousePositionEvent>(payload(0)).Position;
    const auto delta = std::get<input::MouseMotionEvent>(payload(1)).Delta;
    EXPECT_FLOAT_EQ(position.X, 200.F);
    EXPECT_FLOAT_EQ(position.Y, -100.F);
    EXPECT_FLOAT_EQ(delta.X, 300.F);
    EXPECT_FLOAT_EQ(delta.Y, -19.F);
    EXPECT_FLOAT_EQ(std::get<input::MouseWheelEvent>(payload(2)).Delta.Y, -0.5F);
    EXPECT_FLOAT_EQ(std::get<input::MouseWheelEvent>(payload(3)).Delta.X, 0.5F);
    for (size_t i = 0; i < 5; ++i)
    {
        const auto button = std::get<input::MouseButtonEvent>(payload(4 + i));
        EXPECT_EQ(button.Button, static_cast<input::MouseButton>(i));
        EXPECT_EQ(button.Down, (i % 2) == 0);
    }
}
} // namespace
} // namespace pg::app::detail
