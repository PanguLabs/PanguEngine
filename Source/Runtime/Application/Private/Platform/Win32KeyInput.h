#pragma once

#include <windows.h> // IWYU pragma: keep

#include <cstdint>
#include <minwindef.h>
#include <optional>
#include <winuser.h>

namespace pg::app::detail
{
inline constexpr std::uint8_t kVirtualKeyE = 'E';

struct Win32KeyEvent
{
    std::uint8_t Code;
    bool Pressed;
    bool Repeat;
};

[[nodiscard]] inline std::optional<Win32KeyEvent> DecodeWin32Key(UINT message, WPARAM key, LPARAM state) noexcept
{
    const bool pressed = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    if (key > 255 || (!pressed && message != WM_KEYUP && message != WM_SYSKEYUP))
    {
        return std::nullopt;
    }
    constexpr auto kPreviousKeyState = std::uintptr_t{1} << 30U;
    return Win32KeyEvent{
        .Code = static_cast<std::uint8_t>(key),
        .Pressed = pressed,
        .Repeat = pressed && (static_cast<std::uintptr_t>(state) & kPreviousKeyState) != 0,
    };
}
} // namespace pg::app::detail
