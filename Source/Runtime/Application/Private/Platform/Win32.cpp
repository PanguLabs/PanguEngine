#ifdef PG_PROJECT_GRAPHICS_HOST
#include "../GraphicsApplication.h"
#include <EngineHost.h>
#include <utility>
#else
#include "../FixtureGraphics.h"
#endif

#include "NativeSurface.h"
#include "Win32KeyInput.h"
#include "Win32WindowSupport.h"

#include <windows.h> // IWYU pragma: keep

#include <GameEntry.h>
#include <Result.h>
#include <WorldInput.h>
#include <basetsd.h>
#include <libloaderapi.h>
#include <minwindef.h>
#include <windef.h>
#include <winuser.h>

#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace pg::app::detail
{
namespace
{
constexpr const wchar_t* kWindowClass = L"PanguApplication";
constexpr const wchar_t* kWindowTitle = L"Pangu Application";
constexpr int kInitialWidth = 720;
constexpr int kInitialHeight = 480;

struct WindowInput
{
    void SetEPressed(bool pressed) noexcept
    {
        if (EPressed != pressed)
        {
            Keys.push_back({.Key = Key::kE, .Pressed = pressed});
            EPressed = pressed;
        }
    }

    std::vector<KeyTransition> Keys;
    bool EPressed{};
};

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        // Win32 将初始化结构与自定义窗口数据通过整数消息参数传入。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
    auto* input = reinterpret_cast<WindowInput*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (input != nullptr)
    {
        if (const auto key = DecodeWin32Key(message, wParam, lParam); key && key->Code == kVirtualKeyE && !key->Repeat)
        {
            input->SetEPressed(key->Pressed);
        }
        else if (message == WM_KILLFOCUS)
        {
            input->SetEPressed(false);
        }
    }
    if (message == WM_CLOSE)
    {
        // 保持 HWND 有效，直到 Renderer 确认当前 Surface 已退休。
        PostQuitMessage(0);
        return 0;
    }
    if (message == WM_DPICHANGED)
    {
        ResizeForWin32DpiChange(window, lParam);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

class Win32Window final : public DesktopWindow
{
public:
    Win32Window() noexcept = default;
    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;
    Win32Window(Win32Window&&) = delete;
    Win32Window& operator=(Win32Window&&) = delete;

    ~Win32Window() override
    {
        if (Window != nullptr)
        {
            DestroyWindow(Window);
        }
        if (Class != 0)
        {
            UnregisterClassW(kWindowClass, Instance);
        }
    }

    [[nodiscard]] Status Create() noexcept
    {
        if (const auto dpi = EnableWin32DpiAwareness(); !dpi)
        {
            return dpi;
        }
        Instance = GetModuleHandleW(nullptr);
        if (Instance == nullptr)
        {
            return Win32WindowError();
        }
        WNDCLASSW description{};
        description.lpfnWndProc = WindowProc;
        description.hInstance = Instance;
        description.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        description.lpszClassName = kWindowClass;
        Class = RegisterClassW(&description);
        if (Class == 0)
        {
            return Win32WindowError();
        }
        Window = CreateWindowW(kWindowClass, kWindowTitle, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                               kInitialWidth, kInitialHeight, nullptr, nullptr, Instance, &Input);
        if (Window == nullptr)
        {
            return Win32WindowError();
        }
        ShowWindow(Window, SW_SHOWNORMAL);
        return {};
    }

    [[nodiscard]] Result<std::optional<Drawable>> Poll() noexcept override
    {
        MSG event{};
        while (PeekMessageW(&event, nullptr, 0, 0, PM_REMOVE) != FALSE)
        {
            if (event.message == WM_QUIT)
            {
                return std::nullopt;
            }
            TranslateMessage(&event);
            DispatchMessageW(&event);
        }
        const renderer::NativeSurface surface{renderer::Win32Surface{.Window = Window}};
        if (IsIconic(Window) != FALSE)
        {
            return Drawable{.Surface = surface, .Size = {}};
        }
        const auto client = Win32ClientPixels(Window);
        if (!client)
        {
            return std::unexpected(client.error());
        }
        return Drawable{.Surface = surface, .Size = *client};
    }

    [[nodiscard]] Status WaitForEvent() noexcept override
    {
        return WaitMessage() != FALSE ? Status{} : Win32WindowError();
    }

    [[nodiscard]] std::span<const KeyTransition> KeyTransitions() const noexcept override { return Input.Keys; }
    void ClearKeyTransitions() noexcept override { Input.Keys.clear(); }

private:
    WindowInput Input;
    HINSTANCE Instance{};
    HWND Window{};
    ATOM Class{};
};
} // namespace
} // namespace pg::app::detail

#ifdef PG_PROJECT_GRAPHICS_HOST
pg::Status pg::app::detail::RunPlatformGame(const engine::EngineHost& host, GameEntry& entry,
                                            renderer::RendererOpenDesc desc) noexcept
{
    Win32Window window;
    const auto created = window.Create();
    return created ? RunGameGraphics(host, window, entry, std::move(desc)) : created;
}
#else
int main()
{
    pg::app::detail::Win32Window window;
    const auto created = window.Create();
    return pg::app::detail::GraphicsExitCode(created ? pg::app::detail::RunFixtureGraphics(window) : created);
}
#endif
