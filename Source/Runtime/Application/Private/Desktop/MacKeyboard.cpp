#include "DesktopDevice.h"
#include "DesktopEvents.h"
#include "NativeView.h"
#include <Carbon/Carbon.h> // IWYU pragma: keep
#include <IOKit/hidsystem/IOLLEvent.h>
#include <InputEvent.h>
#include <cstdint>
#include <utility>

namespace pg::app::detail
{
namespace
{
input::PhysicalKey Physical(std::uint16_t code) noexcept
{
    using enum input::PhysicalKey;
    switch (code)
    {
    case kVK_ANSI_A:
        return kA;
    case kVK_ANSI_B:
        return kB;
    case kVK_ANSI_C:
        return kC;
    case kVK_ANSI_D:
        return kD;
    case kVK_ANSI_E:
        return kE;
    case kVK_ANSI_F:
        return kF;
    case kVK_ANSI_G:
        return kG;
    case kVK_ANSI_H:
        return kH;
    case kVK_ANSI_I:
        return kI;
    case kVK_ANSI_J:
        return kJ;
    case kVK_ANSI_K:
        return kK;
    case kVK_ANSI_L:
        return kL;
    case kVK_ANSI_M:
        return kM;
    case kVK_ANSI_N:
        return kN;
    case kVK_ANSI_O:
        return kO;
    case kVK_ANSI_P:
        return kP;
    case kVK_ANSI_Q:
        return kQ;
    case kVK_ANSI_R:
        return kR;
    case kVK_ANSI_S:
        return kS;
    case kVK_ANSI_T:
        return kT;
    case kVK_ANSI_U:
        return kU;
    case kVK_ANSI_V:
        return kV;
    case kVK_ANSI_W:
        return kW;
    case kVK_ANSI_X:
        return kX;
    case kVK_ANSI_Y:
        return kY;
    case kVK_ANSI_Z:
        return kZ;
    case kVK_ANSI_0:
        return kDigit0;
    case kVK_ANSI_1:
        return kDigit1;
    case kVK_ANSI_2:
        return kDigit2;
    case kVK_ANSI_3:
        return kDigit3;
    case kVK_ANSI_4:
        return kDigit4;
    case kVK_ANSI_5:
        return kDigit5;
    case kVK_ANSI_6:
        return kDigit6;
    case kVK_ANSI_7:
        return kDigit7;
    case kVK_ANSI_8:
        return kDigit8;
    case kVK_ANSI_9:
        return kDigit9;
    case kVK_Return:
        return kEnter;
    case kVK_Escape:
        return kEscape;
    case kVK_Delete:
        return kBackspace;
    case kVK_Tab:
        return kTab;
    case kVK_Space:
        return kSpace;
    case kVK_ANSI_Minus:
        return kMinus;
    case kVK_ANSI_Equal:
        return kEqual;
    case kVK_ANSI_LeftBracket:
        return kLeftBracket;
    case kVK_ANSI_RightBracket:
        return kRightBracket;
    case kVK_ANSI_Backslash:
        return kBackslash;
    case kVK_ANSI_Semicolon:
        return kSemicolon;
    case kVK_ANSI_Quote:
        return kApostrophe;
    case kVK_ANSI_Grave:
        return kGrave;
    case kVK_ANSI_Comma:
        return kComma;
    case kVK_ANSI_Period:
        return kPeriod;
    case kVK_ANSI_Slash:
        return kSlash;
    case kVK_CapsLock:
        return kCapsLock;
    case kVK_F1:
        return kF1;
    case kVK_F2:
        return kF2;
    case kVK_F3:
        return kF3;
    case kVK_F4:
        return kF4;
    case kVK_F5:
        return kF5;
    case kVK_F6:
        return kF6;
    case kVK_F7:
        return kF7;
    case kVK_F8:
        return kF8;
    case kVK_F9:
        return kF9;
    case kVK_F10:
        return kF10;
    case kVK_F11:
        return kF11;
    case kVK_F12:
        return kF12;
    case kVK_Help:
        return kInsert;
    case kVK_Home:
        return kHome;
    case kVK_PageUp:
        return kPageUp;
    case kVK_ForwardDelete:
        return kDelete;
    case kVK_End:
        return kEnd;
    case kVK_PageDown:
        return kPageDown;
    case kVK_RightArrow:
        return kRight;
    case kVK_LeftArrow:
        return kLeft;
    case kVK_DownArrow:
        return kDown;
    case kVK_UpArrow:
        return kUp;
    case kVK_ANSI_KeypadClear:
        return kNumLock;
    case kVK_ANSI_KeypadDivide:
        return kKeypadDivide;
    case kVK_ANSI_KeypadMultiply:
        return kKeypadMultiply;
    case kVK_ANSI_KeypadMinus:
        return kKeypadSubtract;
    case kVK_ANSI_KeypadPlus:
        return kKeypadAdd;
    case kVK_ANSI_KeypadEnter:
        return kKeypadEnter;
    case kVK_ANSI_Keypad0:
        return kKeypad0;
    case kVK_ANSI_Keypad1:
        return kKeypad1;
    case kVK_ANSI_Keypad2:
        return kKeypad2;
    case kVK_ANSI_Keypad3:
        return kKeypad3;
    case kVK_ANSI_Keypad4:
        return kKeypad4;
    case kVK_ANSI_Keypad5:
        return kKeypad5;
    case kVK_ANSI_Keypad6:
        return kKeypad6;
    case kVK_ANSI_Keypad7:
        return kKeypad7;
    case kVK_ANSI_Keypad8:
        return kKeypad8;
    case kVK_ANSI_Keypad9:
        return kKeypad9;
    case kVK_ANSI_KeypadDecimal:
        return kKeypadDecimal;
    case kVK_ANSI_KeypadEquals:
        return kKeypadEqual;
    case kVK_JIS_KeypadComma:
        return kKeypadComma;
    case kVK_Control:
        return kLeftControl;
    case kVK_Shift:
        return kLeftShift;
    case kVK_Option:
        return kLeftAlt;
    case kVK_Command:
        return kLeftGui;
    case kVK_RightControl:
        return kRightControl;
    case kVK_RightShift:
        return kRightShift;
    case kVK_RightOption:
        return kRightAlt;
    case kVK_RightCommand:
        return kRightGui;
    default:
        return kUnknown;
    }
}

std::uint64_t ModifierMask(input::PhysicalKey physical) noexcept
{
    using enum input::PhysicalKey;
    switch (physical)
    {
    case kLeftControl:
        return NX_DEVICELCTLKEYMASK;
    case kRightControl:
        return NX_DEVICERCTLKEYMASK;
    case kLeftShift:
        return NX_DEVICELSHIFTKEYMASK;
    case kRightShift:
        return NX_DEVICERSHIFTKEYMASK;
    case kLeftAlt:
        return NX_DEVICELALTKEYMASK;
    case kRightAlt:
        return NX_DEVICERALTKEYMASK;
    case kLeftGui:
        return NX_DEVICELCMDKEYMASK;
    case kRightGui:
        return NX_DEVICERCMDKEYMASK;
    case kCapsLock:
        return NX_ALPHASHIFTMASK;
    default:
        return 0;
    }
}

input::LogicalKey Logical(input::PhysicalKey physical, char32_t character)
{
    using K = input::PhysicalKey;
    using enum input::NamedKey;
    if (physical >= K::kF1 && physical <= K::kF12)
    {
        return static_cast<input::NamedKey>(std::to_underlying(kF1) + std::to_underlying(physical) -
                                            std::to_underlying(K::kF1));
    }
    switch (physical)
    {
    case K::kEnter:
    case K::kKeypadEnter:
        return kEnter;
    case K::kEscape:
        return kEscape;
    case K::kBackspace:
        return kBackspace;
    case K::kTab:
        return kTab;
    case K::kDelete:
        return kDelete;
    case K::kInsert:
        return kInsert;
    case K::kHome:
        return kHome;
    case K::kEnd:
        return kEnd;
    case K::kPageUp:
        return kPageUp;
    case K::kPageDown:
        return kPageDown;
    case K::kLeft:
        return kLeft;
    case K::kRight:
        return kRight;
    case K::kUp:
        return kUp;
    case K::kDown:
        return kDown;
    case K::kLeftControl:
    case K::kRightControl:
        return kControl;
    case K::kLeftShift:
    case K::kRightShift:
        return kShift;
    case K::kLeftAlt:
    case K::kRightAlt:
        return kAlt;
    case K::kLeftGui:
    case K::kRightGui:
        return kGui;
    default:
        return character == U'\0' ? input::LogicalKey{kUnknown} : input::LogicalKey{character};
    }
}
} // namespace

void DesktopEvents::OnSample(const window::detail::KeySample& sample, const window::Metrics& metrics)
{
    using window::detail::KeyAction;
    const auto physical = Physical(sample.Code);
    const auto modifier = ModifierMask(physical);
    if (physical == input::PhysicalKey::kUnknown || (sample.Action == KeyAction::kModifiers && modifier == 0))
    {
        return;
    }
    const bool down =
        sample.Action == KeyAction::kModifiers ? (sample.Modifiers & modifier) != 0 : sample.Action == KeyAction::kDown;
    const auto index = std::to_underlying(physical);
    const bool held = State.Held.test(index);
    const bool repeat = down && sample.Repeat;
    // 失焦后可能仍收到旧按键的重复或释放，等待新的实际按下。
    if ((repeat && !held) || (!repeat && down == held))
    {
        return;
    }
    const bool consumed =
        ImeKeys.test(index) || (down && sample.Action == KeyAction::kDown && (sample.ConsumedByIme || Composing));
    ImeKeys.set(index, down && consumed);
    State.Held.set(index, down);
    AppendInput(kKeyboardDevice, metrics,
                input::KeyEvent{
                    .Physical = physical,
                    .Logical = Logical(physical, sample.Character),
                    .Down = down,
                    .Repeat = repeat,
                    .ConsumedByIme = consumed,
                },
                *this);
}
} // namespace pg::app::detail
