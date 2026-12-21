#include "Result.h"
#include "Window.h"
#include "WindowState.h"
#include "WindowTypes.h"
#include <bit>
#include <gtest/gtest.h>
#include <minwindef.h>
#include <optional>
#include <processthreadsapi.h>
#include <string>
#include <string_view>
#include <thread>
#include <winbase.h>
#include <windef.h>
#include <winnt.h>
#include <winuser.h>

namespace pg::window
{
namespace
{
class ControlSink final : public EventSink
{
public:
    Status OnWindow(const WindowEvent& event) override
    {
        if (event.Ack)
        {
            Last = *event.Ack;
        }
        return {};
    }
    Confirmation Last{};
};
TEST(NativeControl, RoundTrip)
{
    ControlSink sink;
    Window window;
    ASSERT_TRUE(window.Open({}, Role::kGame, sink));
    auto* const handle = detail::BorrowNative(window).Handle;
    RECT before{};
    ASSERT_TRUE(GetWindowRect(handle, &before));
    const auto original = window.Current();
    for (const auto mode : {Mode::kBorderless, Mode::kBorderless, Mode::kWindowed, Mode::kBorderless, Mode::kWindowed})
    {
        ASSERT_TRUE(window.Apply(7, mode));
        ASSERT_NE(sink.Last.Token, 0U);
        ASSERT_EQ(sink.Last.Outcome, Outcome::kSucceeded);
        EXPECT_EQ(sink.Last.Actual.Display, mode);
        if (mode == Mode::kBorderless)
        {
            RECT monitor{};
            ASSERT_TRUE(GetWindowRect(handle, &monitor));
            RECT const suggested = before;
            SendMessageW(handle, WM_DPICHANGED, MAKEWPARAM(144, 144), std::bit_cast<LPARAM>(&suggested));
            RECT current{};
            ASSERT_TRUE(GetWindowRect(handle, &current));
            EXPECT_TRUE(EqualRect(&monitor, &current));
        }
    }
    const auto restored = window.Current();
    EXPECT_EQ(restored.Display, Mode::kWindowed);
    EXPECT_NEAR(original.Content.Width, restored.Content.Width, 1);
    EXPECT_NEAR(original.Content.Height, restored.Content.Height, 1);
    RECT after{};
    ASSERT_TRUE(GetWindowRect(handle, &after));
    EXPECT_NEAR(before.left, after.left, 1);
    EXPECT_NEAR(before.top, after.top, 1);
    ASSERT_TRUE(window.Apply(8, Extent{}));
    ASSERT_NE(sink.Last.Token, 0U);
    EXPECT_EQ(sink.Last.Outcome, Outcome::kFailed);
    EXPECT_EQ(window.Current().Content, restored.Content);
}
void CheckPointerOwnership()
{
    ControlSink sink;
    Window window;
    ASSERT_TRUE(window.Open({}, Role::kGame, sink));
    auto* const handle = detail::BorrowNative(window).Handle;
    SetForegroundWindow(handle);
    SetFocus(handle);
    ASSERT_EQ(GetFocus(), handle);
    ASSERT_TRUE(window.Apply(1, Capture{true}));
    ASSERT_NE(sink.Last.Token, 0U);
    if (GetForegroundWindow() == handle)
    {
        ASSERT_EQ(sink.Last.Outcome, Outcome::kSucceeded);
    }
    else
    {
        // 非输入桌面可以没有前台窗口。先验证拒绝，再在该隔离桌面验证生产使用的捕获原语。
        ASSERT_EQ(sink.Last.Outcome, Outcome::kFailed);
        ASSERT_NE(GetCapture(), handle);
        ASSERT_TRUE(detail::AcquireFocusedCapture(handle));
    }
    EXPECT_EQ(GetCapture(), handle);
    ASSERT_TRUE(window.Apply(2, Capture{false}));
    EXPECT_NE(GetCapture(), handle);
    ASSERT_TRUE(window.SetCursor(CursorShape::kText, true));
    ASSERT_TRUE(window.Close());
    EXPECT_FALSE(window.SetCursor(CursorShape::kArrow, true));
    EXPECT_FALSE(window.ReadClipboard());
    EXPECT_FALSE(window.WriteClipboard("closed"));
}

TEST(NativeControl, InitiallyBorderless)
{
    ControlSink sink;
    Window window;
    Settings settings;
    settings.Display = Mode::kBorderless;
    settings.Resizable = false;
    ASSERT_TRUE(window.Open(settings, Role::kGame, sink));
    ASSERT_TRUE(window.Apply(1, Mode::kWindowed));
    ASSERT_NE(sink.Last.Token, 0U);
    EXPECT_EQ(sink.Last.Outcome, Outcome::kSucceeded);
    EXPECT_TRUE(IsWindowVisible(detail::BorrowNative(window).Handle));
    EXPECT_EQ(window.Current().Content, settings.Content);
    EXPECT_FALSE(window.Supported().Size);
    ASSERT_TRUE(window.Apply(2, Extent{.Width = 640, .Height = 480}));
    EXPECT_EQ(sink.Last.Outcome, Outcome::kUnsupported);
    ASSERT_TRUE(window.Apply(3, std::string{"窗口标题"}));
    EXPECT_EQ(sink.Last.Outcome, Outcome::kSucceeded);
}
TEST(NativeControl, PointerOwnership)
{
    // 在独立桌面创建窗口，测试线程不切换用户可见的输入桌面。
    const auto name = L"PanguWindowControl" + std::to_wstring(GetCurrentProcessId());
    auto* const desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    ASSERT_NE(desktop, nullptr);
    std::jthread(
        [desktop]
        {
            ASSERT_TRUE(SetThreadDesktop(desktop));
            CheckPointerOwnership();
        })
        .join();
    EXPECT_TRUE(CloseDesktop(desktop));
}
TEST(NativeControl, ClipOwnership)
{
    static int releases{};
    releases = 0;
    static constexpr RECT kBounds{.left = 1, .top = 2, .right = 30, .bottom = 40};
    std::optional<RECT> owned = kBounds;
    detail::ClipApi api{
        .Set = +[](const RECT* requested) -> BOOL
        {
            if (requested == nullptr)
            {
                ++releases;
            }
            return TRUE;
        },
        .Get = +[](RECT* current) -> BOOL
        {
            *current = {.left = 5, .top = 6, .right = 70, .bottom = 80};
            return TRUE;
        },
    };
    EXPECT_FALSE(detail::SetOwnedClip(owned, &kBounds, api));
    EXPECT_FALSE(owned);
    EXPECT_EQ(releases, 0);
    owned = kBounds;
    EXPECT_TRUE(detail::SetOwnedClip(owned, nullptr, api));
    EXPECT_FALSE(owned);
    EXPECT_EQ(releases, 0);
    api.Get = +[](RECT*) -> BOOL { return FALSE; };
    EXPECT_FALSE(detail::SetOwnedClip(owned, &kBounds, api));
    EXPECT_TRUE(owned);
    EXPECT_FALSE(detail::SetOwnedClip(owned, nullptr, api));
    EXPECT_EQ(releases, 0);
    api.Get = +[](RECT* current) -> BOOL
    {
        *current = kBounds;
        return TRUE;
    };
    EXPECT_TRUE(detail::SetOwnedClip(owned, nullptr, api));
    EXPECT_FALSE(owned);
    EXPECT_EQ(releases, 1);
}
TEST(NativeControl, IsolatedClipboard)
{
    // 假剪贴板只接管本用例的 HGLOBAL；所有五个入口均替换，不接触系统剪贴板。
    static HGLOBAL storage{};
    detail::ClipboardApi api{
        .Open = +[](HWND) -> BOOL { return TRUE; },
        .Close = +[] -> BOOL { return TRUE; },
        .Empty = +[] -> BOOL
        {
            if (storage)
            {
                GlobalFree(storage);
                storage = nullptr;
            }
            return TRUE;
        },
        .Set = +[](UINT format, HANDLE data) -> HANDLE
        {
            if (format != CF_UNICODETEXT)
            {
                return nullptr;
            }
            storage = data;
            return data;
        },
        .Get = +[](UINT format) -> HANDLE { return format == CF_UNICODETEXT ? storage : nullptr; },
    };
    EXPECT_FALSE(detail::ReadClipboardText(nullptr, api));
    ASSERT_TRUE(detail::WriteClipboardText(nullptr, "剪贴板 🌍", api));
    EXPECT_EQ(detail::ReadClipboardText(nullptr, api).value_or(""), "剪贴板 🌍");
    EXPECT_FALSE(detail::WriteClipboardText(nullptr, std::string_view("a\0b", 3), api));
    api.Open = +[](HWND) -> BOOL { return FALSE; };
    EXPECT_FALSE(detail::ReadClipboardText(nullptr, api));
    EXPECT_FALSE(detail::WriteClipboardText(nullptr, "busy", api));
    EXPECT_TRUE(api.Empty());
}
} // namespace
} // namespace pg::window
