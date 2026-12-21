#pragma once

#include "NativeView.h"
#include <Error.h>
#include <Result.h>
#include <Window.h>
#include <expected>
#include <optional>
#include <thread>

namespace pg::window::detail
{
enum class Failure : std::uint8_t
{
    kWrongThread = 1,
    kBusy,
    kClosed,
    kNative,
    kInvalidArgument,
    kDpiContext,
    kTextInputUnavailable,
};
[[nodiscard]] inline std::unexpected<Error> Fail(Failure code, DWORD native = 0)
{
    constexpr auto kDomain = ErrorDomainId::Constant<0x70672e77696eULL>();
    const auto value = static_cast<std::uint32_t>(code);
    if (native == 0)
    {
        return std::unexpected(Error(kDomain, value));
    }
    return std::unexpected(Error(kDomain, value, {.Source = NativeErrorSourceId{0x77696e3332ULL}, .Value = native}));
}

[[nodiscard]] Result<std::wstring> ToWide(std::string_view text);
[[nodiscard]] Status SizeClient(HWND handle, Extent content, DWORD style, Mode display);
[[nodiscard]] PG_WINDOW_API Status AcquireFocusedCapture(HWND handle);
struct ClipApi
{
    decltype(&ClipCursor) Set{ClipCursor};
    decltype(&GetClipCursor) Get{GetClipCursor};
};
[[nodiscard]] PG_WINDOW_API Status SetOwnedClip(std::optional<RECT>& owned, const RECT* bounds, const ClipApi& api);

struct SavedWindow
{
    WINDOWPLACEMENT Placement{};
    DWORD Style{};
    Extent Content{};
};

// 可替换系统剪贴板入口，使失败路径和 Unicode 往返可以在隔离存储中验证。
struct ClipboardApi
{
    decltype(&OpenClipboard) Open{OpenClipboard};
    decltype(&CloseClipboard) Close{CloseClipboard};
    decltype(&EmptyClipboard) Empty{EmptyClipboard};
    decltype(&SetClipboardData) Set{SetClipboardData};
    decltype(&GetClipboardData) Get{GetClipboardData};
};
[[nodiscard]] PG_WINDOW_API Status WriteClipboardText(HWND owner, std::string_view text, const ClipboardApi& api);
[[nodiscard]] PG_WINDOW_API Result<std::string> ReadClipboardText(HWND owner, const ClipboardApi& api);

struct WindowState
{
    std::thread::id Owner{std::this_thread::get_id()};
    HWND Handle{};
    HINSTANCE Instance{};
    LPCWSTR ClassName{};
    EventSink* Sink{};
    NativeEventSink* NativeSink{};
    Metrics Actual;
    Status DispatchResult;
    bool InCallback{};
    bool TextEnabled{};
    bool Resizable{};
    std::optional<SavedWindow> Windowed;
    HCURSOR Cursor{};
    bool CursorVisible{true};
    bool Releasing{};
    std::optional<RECT> OwnedClip;

    [[nodiscard]] Status SwitchMode(Mode mode);
    [[nodiscard]] Status SetCaptureEnabled(bool enabled);
    [[nodiscard]] Status SetRelative(bool enabled);
    void RevokePointer();
    [[nodiscard]] Status RefreshCursor() const;

    [[nodiscard]] Status CheckThread() const;
    [[nodiscard]] Status CheckOpen() const;
    [[nodiscard]] Status Refresh();
    [[nodiscard]] Status TakeResult();
    void Record(Status result);
    void Notify(EventKind kind);
    static LRESULT CALLBACK Procedure(HWND handle, UINT id, WPARAM wParam, LPARAM lParam);
};
} // namespace pg::window::detail
