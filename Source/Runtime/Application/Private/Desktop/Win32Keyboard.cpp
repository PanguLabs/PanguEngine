#include "DesktopEvents.h"
#include "InputEvent.h"
#include "Result.h"
#include "Win32Input.h"
#include "Window.h"
#include <array>
#include <basetsd.h>
#include <chrono>
#include <cstdint>
#include <minwindef.h>
#include <utility>
#include <vector>
#include <winnls.h>
#include <winuser.h>

namespace pg::app::detail
{
namespace
{
// Set 1 基础扫描码 0x00–0x58 到 USB HID 键盘用法编号，0 表示未知。
constexpr auto kScanUsages = std::to_array<std::uint8_t>({
    0,    0x29, 0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2d, 0x2e, 0x2a, 0x2b, 0x14, 0x1a,
    0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c, 0x12, 0x13, 0x2f, 0x30, 0x28, 0xe0, 0x04, 0x16, 0x07, 0x09, 0x0a, 0x0b,
    0x0d, 0x0e, 0x0f, 0x33, 0x34, 0x35, 0xe1, 0x31, 0x1d, 0x1b, 0x06, 0x19, 0x05, 0x11, 0x10, 0x36, 0x37, 0x38,
    0xe5, 0x55, 0xe2, 0x2c, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, 0x53, 0x47, 0x5f,
    0x60, 0x61, 0x56, 0x5c, 0x5d, 0x5e, 0x57, 0x59, 0x5a, 0x5b, 0x62, 0x63, 0,    0,    0x64, 0x44, 0x45,
});

[[nodiscard]] input::PhysicalKey Physical(UINT scan, bool extended, WPARAM vk)
{
    using enum input::PhysicalKey;
    if (vk == VK_PAUSE)
    {
        return kPause;
    }
    if (!extended)
    {
        return scan < kScanUsages.size() ? static_cast<input::PhysicalKey>(kScanUsages.at(scan)) : kUnknown;
    }
    switch (scan)
    {
    case 0x1c:
        return static_cast<input::PhysicalKey>(0x58); // 小键盘 Enter
    case 0x1d:
        return kRightControl;
    case 0x35:
        return static_cast<input::PhysicalKey>(0x54);
    case 0x37:
        return kPrintScreen;
    case 0x38:
        return kRightAlt;
    case 0x45:
        return static_cast<input::PhysicalKey>(0x53);
    case 0x47:
        return kHome;
    case 0x48:
        return kUp;
    case 0x49:
        return kPageUp;
    case 0x4b:
        return kLeft;
    case 0x4d:
        return kRight;
    case 0x4f:
        return kEnd;
    case 0x50:
        return kDown;
    case 0x51:
        return kPageDown;
    case 0x52:
        return kInsert;
    case 0x53:
        return kDelete;
    case 0x5b:
        return kLeftGui;
    case 0x5c:
        return kRightGui;
    case 0x5d:
        return static_cast<input::PhysicalKey>(0x65);
    default:
        return kUnknown;
    }
}

[[nodiscard]] input::LogicalKey ResolveLogical(const NativeMessage& message)
{
    using enum input::NamedKey;
    const auto vk = static_cast<UINT>(message.WParam);
    switch (vk)
    {
    case VK_RETURN:
        return kEnter;
    case VK_ESCAPE:
        return kEscape;
    case VK_BACK:
        return kBackspace;
    case VK_TAB:
        return kTab;
    case VK_DELETE:
        return kDelete;
    case VK_INSERT:
        return kInsert;
    case VK_HOME:
        return kHome;
    case VK_END:
        return kEnd;
    case VK_PRIOR:
        return kPageUp;
    case VK_NEXT:
        return kPageDown;
    case VK_LEFT:
        return kLeft;
    case VK_RIGHT:
        return kRight;
    case VK_UP:
        return kUp;
    case VK_DOWN:
        return kDown;
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
        return kControl;
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
        return kShift;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
        return kAlt;
    case VK_LWIN:
    case VK_RWIN:
        return kGui;
    default:
        break;
    }
    if (vk >= VK_F1 && vk <= VK_F12)
    {
        return static_cast<input::NamedKey>(std::to_underlying(kF1) + vk - VK_F1);
    }
    std::array<BYTE, 256> state{};
    if (GetKeyboardState(state.data()) == 0)
    {
        return kUnknown;
    }
    std::array<wchar_t, 8> units{};
    const auto scan = (static_cast<UINT_PTR>(message.LParam) >> 16U) & 0xffU;
    // 位 2 保留系统死键缓冲，实际文本由 TranslateMessage 产生。
    const int count = ToUnicodeEx(vk, static_cast<UINT>(scan), state.data(), units.data(),
                                  static_cast<int>(units.size()), 4, GetKeyboardLayout(0));
    const auto first = units.front();
    const auto second = units.at(1);
    if (count == 2 && IS_SURROGATE_PAIR(first, second))
    {
        return static_cast<char32_t>(0x10000U + ((first - 0xd800U) << 10U) + second - 0xdc00U);
    }
    if (count != 0 && first >= L' ' && (first < 0xd800U || first > 0xdfffU))
    {
        return static_cast<char32_t>(first);
    }
    return kUnknown;
}
} // namespace

void DesktopEvents::Push(DesktopEvent event) { Pending.push_back(std::move(event)); }
std::vector<DesktopEvent> DesktopEvents::Drain() { return std::exchange(Pending, {}); }
Status DesktopEvents::OnWindow(const window::WindowEvent& event)
{
    Push(event);
    return {};
}
Status DesktopEvents::OnMessage(const NativeMessage& message)
{
    return TranslateMessageInput(message, message.Actual, *this);
}

void AppendInput(input::DeviceId device, const window::Metrics& metrics, input::EventPayload payload,
                 DesktopEvents& events)
{
    events.Push(input::Event{
        .Timestamp = std::chrono::steady_clock::now(),
        .DeviceId = device,
        .WindowId = metrics.Id,
        .Payload = std::move(payload),
    });
}

void AppendKey(const NativeMessage& message, const window::Metrics& metrics, input::LogicalKey logical,
               DesktopEvents& events)
{
    const auto bits = static_cast<UINT_PTR>(message.LParam);
    const auto scan = static_cast<UINT>((bits >> 16U) & 0xffU);
    const bool extended = (bits & (1U << 24U)) != 0;
    const bool down = message.Id == WM_KEYDOWN || message.Id == WM_SYSKEYDOWN;
    auto& state = events.Keyboard();
    const auto index = scan + (extended ? 256U : 0U);
    const bool consumed = state.Composing || message.WParam == VK_PROCESSKEY || state.ImeKeys.test(index);
    state.ImeKeys.set(index, down && consumed);
    AppendInput(kKeyboardDevice, metrics,
                input::KeyEvent{
                    .Physical = Physical(scan, extended, message.WParam),
                    .Logical = logical,
                    .Down = down,
                    .Repeat = down && (bits & (1U << 30U)) != 0,
                    .ConsumedByIme = consumed,
                },
                events);
}

Status TranslateMessageInput(const NativeMessage& message, const window::Metrics& metrics, DesktopEvents& events)
{
    switch (message.Id)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP:
        AppendKey(message, metrics, ResolveLogical(message), events);
        return {};
    case WM_CREATE:
    case WM_INPUT:
        return TranslatePointer(message, metrics, events);
    default:
        if (message.Id >= WM_MOUSEFIRST && message.Id <= WM_MOUSELAST)
        {
            return TranslatePointer(message, metrics, events);
        }
        return TranslateText(message, metrics, events);
    }
}
} // namespace pg::app::detail
