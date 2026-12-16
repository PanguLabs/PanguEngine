#pragma once

#include <windows.h> // IWYU pragma: keep

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>
#include <cstdint>
#include <errhandlingapi.h>
#include <expected>
#include <minwindef.h>
#include <windef.h>
#include <winerror.h>
#include <winuser.h>

namespace pg::app::detail
{
inline constexpr auto kWindowDomain = ErrorDomainId::Constant<0x70672e617070ULL>();

[[nodiscard]] inline std::unexpected<Error> WindowError() noexcept { return std::unexpected(Error{kWindowDomain, 1}); }

[[nodiscard]] inline std::unexpected<Error> Win32WindowError() noexcept
{
    return std::unexpected(Error{
        kWindowDomain, 1, NativeErrorCode{.Source = NativeErrorSourceId{0x77696e3332ULL}, .Value = GetLastError()}});
}

[[nodiscard]] inline Status EnableWin32DpiAwareness() noexcept
{
    return SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) != FALSE ||
                   GetLastError() == ERROR_ACCESS_DENIED
               ? Status{}
               : Win32WindowError();
}

inline void ResizeForWin32DpiChange(HWND window, LPARAM lParam) noexcept
{
    // WM_DPICHANGED 通过 LPARAM 传递调用期间有效的 RECT 指针。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
    const auto& suggested = *reinterpret_cast<const RECT*>(lParam);
    SetWindowPos(window, nullptr, suggested.left, suggested.top, suggested.right - suggested.left,
                 suggested.bottom - suggested.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

[[nodiscard]] inline Result<renderer::PixelSize> Win32ClientPixels(HWND window) noexcept
{
    RECT client{};
    if (GetClientRect(window, &client) == FALSE)
    {
        return Win32WindowError();
    }
    return renderer::PixelSize{
        .Width = static_cast<std::uint32_t>(client.right - client.left),
        .Height = static_cast<std::uint32_t>(client.bottom - client.top),
    };
}
} // namespace pg::app::detail
