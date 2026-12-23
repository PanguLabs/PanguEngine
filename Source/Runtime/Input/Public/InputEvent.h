#pragma once

#include <InputAction.h>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pg::input
{
using DeviceId = std::uint64_t;
using WindowId = std::uint64_t;

// USB HID 键盘用法页（0x07）；底层可保留未命名的用法编号。
enum class PhysicalKey : std::uint16_t // NOLINT(performance-enum-size) -- 保留 HID 用法编号的完整位宽。
{
    kUnknown = 0x00,
    kA = 0x04,
    kB = 0x05,
    kC = 0x06,
    kD = 0x07,
    kE = 0x08,
    kF = 0x09,
    kG = 0x0a,
    kH = 0x0b,
    kI = 0x0c,
    kJ = 0x0d,
    kK = 0x0e,
    kL = 0x0f,
    kM = 0x10,
    kN = 0x11,
    kO = 0x12,
    kP = 0x13,
    kQ = 0x14,
    kR = 0x15,
    kS = 0x16,
    kT = 0x17,
    kU = 0x18,
    kV = 0x19,
    kW = 0x1a,
    kX = 0x1b,
    kY = 0x1c,
    kZ = 0x1d,
    kDigit1 = 0x1e,
    kDigit2 = 0x1f,
    kDigit3 = 0x20,
    kDigit4 = 0x21,
    kDigit5 = 0x22,
    kDigit6 = 0x23,
    kDigit7 = 0x24,
    kDigit8 = 0x25,
    kDigit9 = 0x26,
    kDigit0 = 0x27,
    kEnter = 0x28,
    kEscape = 0x29,
    kBackspace = 0x2a,
    kTab = 0x2b,
    kSpace = 0x2c,
    kMinus = 0x2d,
    kEqual = 0x2e,
    kLeftBracket = 0x2f,
    kRightBracket = 0x30,
    kBackslash = 0x31,
    kNonUsHash = 0x32,
    kSemicolon = 0x33,
    kApostrophe = 0x34,
    kGrave = 0x35,
    kComma = 0x36,
    kPeriod = 0x37,
    kSlash = 0x38,
    kCapsLock = 0x39,
    kF1 = 0x3a,
    kF2 = 0x3b,
    kF3 = 0x3c,
    kF4 = 0x3d,
    kF5 = 0x3e,
    kF6 = 0x3f,
    kF7 = 0x40,
    kF8 = 0x41,
    kF9 = 0x42,
    kF10 = 0x43,
    kF11 = 0x44,
    kF12 = 0x45,
    kPrintScreen = 0x46,
    kScrollLock = 0x47,
    kPause = 0x48,
    kInsert = 0x49,
    kHome = 0x4a,
    kPageUp = 0x4b,
    kDelete = 0x4c,
    kEnd = 0x4d,
    kPageDown = 0x4e,
    kRight = 0x4f,
    kLeft = 0x50,
    kDown = 0x51,
    kUp = 0x52,
    kNumLock = 0x53,
    kKeypadDivide = 0x54,
    kKeypadMultiply = 0x55,
    kKeypadSubtract = 0x56,
    kKeypadAdd = 0x57,
    kKeypadEnter = 0x58,
    kKeypad1 = 0x59,
    kKeypad2 = 0x5a,
    kKeypad3 = 0x5b,
    kKeypad4 = 0x5c,
    kKeypad5 = 0x5d,
    kKeypad6 = 0x5e,
    kKeypad7 = 0x5f,
    kKeypad8 = 0x60,
    kKeypad9 = 0x61,
    kKeypad0 = 0x62,
    kKeypadDecimal = 0x63,
    kKeypadEqual = 0x67,
    kKeypadComma = 0x85,
    kLeftControl = 0xe0,
    kLeftShift = 0xe1,
    kLeftAlt = 0xe2,
    kLeftGui = 0xe3,
    kRightControl = 0xe4,
    kRightShift = 0xe5,
    kRightAlt = 0xe6,
    kRightGui = 0xe7,
};
enum class NamedKey : std::uint8_t
{
    kUnknown,
    kEnter,
    kEscape,
    kBackspace,
    kTab,
    kDelete,
    kInsert,
    kHome,
    kEnd,
    kPageUp,
    kPageDown,
    kLeft,
    kRight,
    kUp,
    kDown,
    kControl,
    kShift,
    kAlt,
    kGui,
    kF1,
    kF2,
    kF3,
    kF4,
    kF5,
    kF6,
    kF7,
    kF8,
    kF9,
    kF10,
    kF11,
    kF12,
};
using LogicalKey = std::variant<NamedKey, char32_t>;
struct KeyEvent
{
    PhysicalKey Physical{};
    LogicalKey Logical;
    bool Down{};
    bool Repeat{};
    bool ConsumedByIme{};
};
enum class MouseButton : std::uint8_t
{
    kLeft,
    kMiddle,
    kRight,
    kBack,
    kForward,
};
struct MouseButtonEvent
{
    MouseButton Button{};
    bool Down{};
};
struct MousePositionEvent
{
    Axis2 Position{};
};
struct MouseMotionEvent
{
    Axis2 Delta{};
};
struct MouseWheelEvent
{
    Axis2 Delta{};
};
enum class GamepadButton : std::uint8_t
{
    kFaceSouth,
    kFaceEast,
    kFaceWest,
    kFaceNorth,
    kLeftShoulder,
    kRightShoulder,
    kLeftStick,
    kRightStick,
    kDpadUp,
    kDpadDown,
    kDpadLeft,
    kDpadRight,
    kStart,
    kBack,
    kGuide,
};
enum class GamepadStick : std::uint8_t
{
    kLeftStick,
    kRightStick,
};
enum class GamepadTrigger : std::uint8_t
{
    kLeftTrigger,
    kRightTrigger,
};
struct GamepadButtonEvent
{
    GamepadButton Button{};
    bool Down{};
};
struct GamepadStickEvent
{
    GamepadStick Stick{};
    Axis2 Value{};
};
struct GamepadTriggerEvent
{
    GamepadTrigger Trigger{};
    float Value{};
};
enum class TouchPhase : std::uint8_t
{
    kStart,
    kMove,
    kEnd,
    kCancel,
};
struct TouchEvent
{
    std::uint64_t Contact{};
    TouchPhase Phase{};
    Axis2 Position{};
};
struct TextCommitEvent
{
    std::string Text;
};
struct TextCompositionEvent
{
    std::string Text;
};
// 选区在 UTF-8 文本中以字节偏移表示；Anchor 与 Caret 保留选择方向。
struct TextSelectionEvent
{
    std::uint32_t Anchor{};
    std::uint32_t Caret{};
};
enum class DeviceKind : std::uint8_t
{
    kKeyboard,
    kMouse,
    kGamepad,
    kTouch,
};
using DeviceControlSample =
    std::variant<KeyEvent, MouseButtonEvent, GamepadButtonEvent, GamepadStickEvent, GamepadTriggerEvent, TouchEvent>;
struct DeviceSample
{
    DeviceKind Kind{};
    std::string Name;
    std::uint16_t VendorId{};
    std::uint16_t ProductId{};
    std::vector<DeviceControlSample> Controls;
};
struct DeviceConnectedEvent
{
    DeviceSample Sample;
};
struct DeviceDisconnectedEvent
{
};
using EventPayload =
    std::variant<KeyEvent, MouseButtonEvent, MousePositionEvent, MouseMotionEvent, MouseWheelEvent, GamepadButtonEvent,
                 GamepadStickEvent, GamepadTriggerEvent, TouchEvent, TextCommitEvent, TextCompositionEvent,
                 TextSelectionEvent, DeviceConnectedEvent, DeviceDisconnectedEvent>;
struct Event
{
    std::chrono::steady_clock::time_point Timestamp;
    // 接收事件时由 InputSystem 统一赋值。
    std::uint64_t Sequence{};
    input::DeviceId DeviceId{};
    std::optional<input::WindowId> WindowId;
    EventPayload Payload;
    bool SynthesizedFromTouch{};
};
} // namespace pg::input
