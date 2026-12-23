#include "DesktopDevice.h"
#include "DesktopEvents.h"
#include "NativeView.h"
#include "WaylandKeyboardState.h"

#include <InputEvent.h>
#include <Result.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <linux/input-event-codes.h>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <wayland-client-protocol.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon-names.h>
#include <xkbcommon/xkbcommon.h>

namespace pg::app::detail
{
namespace
{
using window::detail::KeyboardClock;
using window::detail::NativeMessage;

constexpr xkb_keycode_t kEvdevKeycodeOffset = 8;

constexpr auto kPhysicalKeys = []
{
    using enum input::PhysicalKey;
    std::array<input::PhysicalKey, KEY_CNT> keys{};
    keys.at(KEY_A) = kA;
    keys.at(KEY_B) = kB;
    keys.at(KEY_C) = kC;
    keys.at(KEY_D) = kD;
    keys.at(KEY_E) = kE;
    keys.at(KEY_F) = kF;
    keys.at(KEY_G) = kG;
    keys.at(KEY_H) = kH;
    keys.at(KEY_I) = kI;
    keys.at(KEY_J) = kJ;
    keys.at(KEY_K) = kK;
    keys.at(KEY_L) = kL;
    keys.at(KEY_M) = kM;
    keys.at(KEY_N) = kN;
    keys.at(KEY_O) = kO;
    keys.at(KEY_P) = kP;
    keys.at(KEY_Q) = kQ;
    keys.at(KEY_R) = kR;
    keys.at(KEY_S) = kS;
    keys.at(KEY_T) = kT;
    keys.at(KEY_U) = kU;
    keys.at(KEY_V) = kV;
    keys.at(KEY_W) = kW;
    keys.at(KEY_X) = kX;
    keys.at(KEY_Y) = kY;
    keys.at(KEY_Z) = kZ;
    keys.at(KEY_1) = kDigit1;
    keys.at(KEY_2) = kDigit2;
    keys.at(KEY_3) = kDigit3;
    keys.at(KEY_4) = kDigit4;
    keys.at(KEY_5) = kDigit5;
    keys.at(KEY_6) = kDigit6;
    keys.at(KEY_7) = kDigit7;
    keys.at(KEY_8) = kDigit8;
    keys.at(KEY_9) = kDigit9;
    keys.at(KEY_0) = kDigit0;
    keys.at(KEY_ENTER) = kEnter;
    keys.at(KEY_ESC) = kEscape;
    keys.at(KEY_BACKSPACE) = kBackspace;
    keys.at(KEY_TAB) = kTab;
    keys.at(KEY_SPACE) = kSpace;
    keys.at(KEY_MINUS) = kMinus;
    keys.at(KEY_EQUAL) = kEqual;
    keys.at(KEY_LEFTBRACE) = kLeftBracket;
    keys.at(KEY_RIGHTBRACE) = kRightBracket;
    keys.at(KEY_BACKSLASH) = kBackslash;
    keys.at(KEY_SEMICOLON) = kSemicolon;
    keys.at(KEY_APOSTROPHE) = kApostrophe;
    keys.at(KEY_GRAVE) = kGrave;
    keys.at(KEY_COMMA) = kComma;
    keys.at(KEY_DOT) = kPeriod;
    keys.at(KEY_SLASH) = kSlash;
    keys.at(KEY_CAPSLOCK) = kCapsLock;
    keys.at(KEY_F1) = kF1;
    keys.at(KEY_F2) = kF2;
    keys.at(KEY_F3) = kF3;
    keys.at(KEY_F4) = kF4;
    keys.at(KEY_F5) = kF5;
    keys.at(KEY_F6) = kF6;
    keys.at(KEY_F7) = kF7;
    keys.at(KEY_F8) = kF8;
    keys.at(KEY_F9) = kF9;
    keys.at(KEY_F10) = kF10;
    keys.at(KEY_F11) = kF11;
    keys.at(KEY_F12) = kF12;
    keys.at(KEY_SYSRQ) = kPrintScreen;
    keys.at(KEY_SCROLLLOCK) = kScrollLock;
    keys.at(KEY_PAUSE) = kPause;
    keys.at(KEY_INSERT) = kInsert;
    keys.at(KEY_HOME) = kHome;
    keys.at(KEY_PAGEUP) = kPageUp;
    keys.at(KEY_DELETE) = kDelete;
    keys.at(KEY_END) = kEnd;
    keys.at(KEY_PAGEDOWN) = kPageDown;
    keys.at(KEY_RIGHT) = kRight;
    keys.at(KEY_LEFT) = kLeft;
    keys.at(KEY_DOWN) = kDown;
    keys.at(KEY_UP) = kUp;
    keys.at(KEY_NUMLOCK) = kNumLock;
    keys.at(KEY_KPSLASH) = kKeypadDivide;
    keys.at(KEY_KPASTERISK) = kKeypadMultiply;
    keys.at(KEY_KPMINUS) = kKeypadSubtract;
    keys.at(KEY_KPPLUS) = kKeypadAdd;
    keys.at(KEY_KPENTER) = kKeypadEnter;
    keys.at(KEY_KP1) = kKeypad1;
    keys.at(KEY_KP2) = kKeypad2;
    keys.at(KEY_KP3) = kKeypad3;
    keys.at(KEY_KP4) = kKeypad4;
    keys.at(KEY_KP5) = kKeypad5;
    keys.at(KEY_KP6) = kKeypad6;
    keys.at(KEY_KP7) = kKeypad7;
    keys.at(KEY_KP8) = kKeypad8;
    keys.at(KEY_KP9) = kKeypad9;
    keys.at(KEY_KP0) = kKeypad0;
    keys.at(KEY_KPDOT) = kKeypadDecimal;
    keys.at(KEY_KPEQUAL) = kKeypadEqual;
    keys.at(KEY_KPCOMMA) = kKeypadComma;
    keys.at(KEY_LEFTCTRL) = kLeftControl;
    keys.at(KEY_LEFTSHIFT) = kLeftShift;
    keys.at(KEY_LEFTALT) = kLeftAlt;
    keys.at(KEY_LEFTMETA) = kLeftGui;
    keys.at(KEY_RIGHTCTRL) = kRightControl;
    keys.at(KEY_RIGHTSHIFT) = kRightShift;
    keys.at(KEY_RIGHTALT) = kRightAlt;
    keys.at(KEY_RIGHTMETA) = kRightGui;
    // evdev 的 ISO 额外键对应 HID Non-US Backslash。
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    keys.at(KEY_102ND) = static_cast<input::PhysicalKey>(0x64);
    return keys;
}();

[[nodiscard]] bool Printable(char32_t character) noexcept
{
    return character >= U' ' && (character < 0x7f || character > 0x9f);
}

[[nodiscard]] input::LogicalKey Logical(xkb_keysym_t symbol) noexcept
{
    using enum input::NamedKey;
    switch (symbol)
    {
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        return kEnter;
    case XKB_KEY_Escape:
        return kEscape;
    case XKB_KEY_BackSpace:
        return kBackspace;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
    case XKB_KEY_KP_Tab:
        return kTab;
    case XKB_KEY_Delete:
    case XKB_KEY_KP_Delete:
        return kDelete;
    case XKB_KEY_Insert:
    case XKB_KEY_KP_Insert:
        return kInsert;
    case XKB_KEY_Home:
    case XKB_KEY_KP_Home:
        return kHome;
    case XKB_KEY_End:
    case XKB_KEY_KP_End:
        return kEnd;
    case XKB_KEY_Page_Up:
    case XKB_KEY_KP_Page_Up:
        return kPageUp;
    case XKB_KEY_Page_Down:
    case XKB_KEY_KP_Page_Down:
        return kPageDown;
    case XKB_KEY_Left:
    case XKB_KEY_KP_Left:
        return kLeft;
    case XKB_KEY_Right:
    case XKB_KEY_KP_Right:
        return kRight;
    case XKB_KEY_Up:
    case XKB_KEY_KP_Up:
        return kUp;
    case XKB_KEY_Down:
    case XKB_KEY_KP_Down:
        return kDown;
    case XKB_KEY_Control_L:
    case XKB_KEY_Control_R:
        return kControl;
    case XKB_KEY_Shift_L:
    case XKB_KEY_Shift_R:
        return kShift;
    case XKB_KEY_Alt_L:
    case XKB_KEY_Alt_R:
    case XKB_KEY_ISO_Level3_Shift:
        return kAlt;
    case XKB_KEY_Super_L:
    case XKB_KEY_Super_R:
        return kGui;
    default:
        if (symbol >= XKB_KEY_F1 && symbol <= XKB_KEY_F12)
        {
            return static_cast<input::NamedKey>(std::to_underlying(kF1) + symbol - XKB_KEY_F1);
        }
        const auto character = static_cast<char32_t>(xkb_keysym_to_utf32(symbol));
        if (Printable(character))
        {
            return character;
        }
        return kUnknown;
    }
}

void ReplaceKeymap(std::string_view text, WaylandKeyboardState& state)
{
    if (text.empty() || text.contains('\0'))
    {
        return;
    }
    const std::unique_ptr<xkb_context, decltype(&xkb_context_unref)> context{xkb_context_new(XKB_CONTEXT_NO_FLAGS),
                                                                             xkb_context_unref};
    if (!context)
    {
        return;
    }
    const std::unique_ptr<xkb_keymap, decltype(&xkb_keymap_unref)> keymap{
        xkb_keymap_new_from_buffer(context.get(), text.data(), text.size(), XKB_KEYMAP_FORMAT_TEXT_V1,
                                   XKB_KEYMAP_COMPILE_NO_FLAGS),
        xkb_keymap_unref};
    if (keymap)
    {
        if (auto* layout = xkb_state_new(keymap.get()))
        {
            state.Layout.reset(layout);
            state.CancelRepeat();
        }
    }
}

void AppendKey(const NativeMessage& message, std::uint32_t code, bool down, bool repeat, DesktopEvents& events)
{
    constexpr std::size_t kUtf8CharacterCapacity = 7;
    auto* layout = events.Keyboard().Layout.get();
    const auto symbol =
        layout != nullptr ? xkb_state_key_get_one_sym(layout, code + kEvdevKeycodeOffset) : XKB_KEY_NoSymbol;
    const auto logical = Logical(symbol);
    const auto physical = kPhysicalKeys.at(code);
    if (physical == input::PhysicalKey::kUnknown && logical == input::LogicalKey{input::NamedKey::kUnknown})
    {
        return;
    }
    AppendInput(kKeyboardDevice, message.Actual,
                input::KeyEvent{.Physical = physical, .Logical = logical, .Down = down, .Repeat = repeat}, events);
    // 合成器通过 wl_keyboard 转交输入法未消费的键。组合期的按下由 ApplyKey 拦截。
    if (!down || !std::holds_alternative<char32_t>(logical) ||
        xkb_state_mod_name_is_active(layout, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 ||
        xkb_state_mod_name_is_active(layout, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0 ||
        xkb_state_mod_name_is_active(layout, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0)
    {
        return;
    }
    std::array<char, kUtf8CharacterCapacity> buffer{};
    const auto size = xkb_keysym_to_utf8(symbol, buffer.data(), buffer.size());
    if (size > 1)
    {
        AppendInput(kKeyboardDevice, message.Actual,
                    input::TextCommitEvent{.Text = std::string(buffer.data(), static_cast<std::size_t>(size - 1))},
                    events);
    }
}

void ApplyKey(const NativeMessage& message, const window::detail::KeyboardKey& key, DesktopEvents& events)
{
    auto& state = events.Keyboard();
    if (!state.Entered || key.Code >= KEY_CNT)
    {
        return;
    }
    if (!state.Focused || state.Suppressed.test(key.Code))
    {
        state.Suppressed.set(key.Code, key.Down);
        return;
    }
    const bool wasPressed = state.Pressed.test(key.Code);
    if ((state.Suspended || state.Composing) && key.Down)
    {
        state.Suppressed.set(key.Code, !wasPressed);
        return;
    }
    if (wasPressed == key.Down)
    {
        return;
    }
    state.Pressed.set(key.Code, key.Down);
    AppendKey(message, key.Code, key.Down, false, events);
    if (!key.Down && state.RepeatingKey == key.Code)
    {
        state.CancelRepeat();
    }
    if (key.Down && state.RepeatRate > 0 && state.Layout &&
        xkb_keymap_key_repeats(xkb_state_get_keymap(state.Layout.get()), key.Code + kEvdevKeycodeOffset) != 0)
    {
        state.RepeatingKey = key.Code;
        state.RepeatAt = message.Time + state.RepeatDelay;
    }
}

void ApplyRepeat(const NativeMessage& message, DesktopEvents& events)
{
    auto& state = events.Keyboard();
    if (state.Focused && !state.Suspended && state.RepeatingKey && state.RepeatAt && message.Time >= *state.RepeatAt)
    {
        AppendKey(message, *state.RepeatingKey, true, true, events);
        // 帧阻塞时跳过已经错过的重复，不集中补发。
        state.RepeatAt = message.Time + std::chrono::duration_cast<KeyboardClock::duration>(std::chrono::seconds{1}) /
                                            state.RepeatRate;
    }
}

void LeaveKeyboard(WaylandKeyboardState& state)
{
    state.LoseFocus();
    state.Suppressed.reset();
    state.Entered = false;
    if (state.Layout)
    {
        xkb_state_update_mask(state.Layout.get(), 0, 0, 0, 0, 0, 0);
    }
}
} // namespace

void WaylandKeyboardState::CancelRepeat() noexcept
{
    RepeatingKey.reset();
    RepeatAt.reset();
}

void WaylandKeyboardState::LoseFocus() noexcept
{
    CancelRepeat();
    Suppressed |= Pressed;
    Pressed.reset();
    Focused = false;
}

Status DesktopEvents::OnMessage(const NativeMessage& message)
{
    if (message.Pointer)
    {
        OnPointer(*message.Pointer, message.Actual);
        return {};
    }
    if (message.Text != nullptr)
    {
        OnText(*message.Text, message.Actual);
        return {};
    }
    using namespace window::detail;
    std::visit(
        [this, &message]<typename Sample>(const Sample& sample)
        {
            if constexpr (std::same_as<Sample, std::monostate>)
            {
                if ((message.Capabilities & WL_SEAT_CAPABILITY_KEYBOARD) == 0)
                {
                    LeaveKeyboard(State);
                    OnTextInputReset(message.Actual);
                    State.Layout.reset();
                    State.RepeatRate = 0;
                }
            }
            else if constexpr (std::same_as<Sample, KeyboardKeymap>)
            {
                ReplaceKeymap(sample.Text, State);
            }
            else if constexpr (std::same_as<Sample, KeyboardEnter>)
            {
                State.Entered = true;
                State.CancelRepeat();
                State.Pressed.reset();
                State.Suppressed.reset();
                for (const auto key : sample.Held)
                {
                    if (key < KEY_CNT)
                    {
                        State.Suppressed.set(key);
                    }
                }
            }
            else if constexpr (std::same_as<Sample, KeyboardLeave>)
            {
                LeaveKeyboard(State);
                OnTextInputReset(message.Actual);
            }
            else if constexpr (std::same_as<Sample, KeyboardKey>)
            {
                ApplyKey(message, sample, *this);
            }
            else if constexpr (std::same_as<Sample, KeyboardModifiers>)
            {
                if (State.Layout)
                {
                    xkb_state_update_mask(State.Layout.get(), sample.Depressed, sample.Latched, sample.Locked, 0, 0,
                                          sample.Group);
                }
            }
            else if constexpr (std::same_as<Sample, KeyboardRepeat>)
            {
                State.CancelRepeat();
                State.RepeatRate = sample.Rate;
                State.RepeatDelay = std::chrono::milliseconds{std::max(sample.Delay, 0)};
            }
            else if constexpr (std::same_as<Sample, KeyboardTick>)
            {
                ApplyRepeat(message, *this);
            }
        },
        message.Sample);
    return {};
}

} // namespace pg::app::detail
