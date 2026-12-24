#pragma once

#include "NativeView.h"
#include "PointerControl.h"
#include "WindowControl.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include <bitset>

@class PanguMacWindowDelegate;
@class PanguMacTextClient;

namespace pg::window::detail
{
[[nodiscard]] bool IsValidContentExtent(Extent content) noexcept;
[[nodiscard]] NSString* ToNSString(std::string_view text);
[[nodiscard]] std::optional<std::string> ToUtf8(NSString* text);

struct WindowState : WindowControl
{
    bool MainThreadOwner{NSThread.isMainThread == YES};
    NSWindow* Handle{};
    NSView* View{};
    CAMetalLayer* Layer{};
    PanguMacWindowDelegate* Delegate{};
    id<NSApplicationDelegate> PreviousDelegate{};
    NSMenu* PreviousMenu{};
    NSMenu* Menu{};
    NativeEventSink* NativeSink{};
    PanguMacTextClient* TextClient{};
    NSTextInputContext* TextContext{};
    std::uint64_t TextSession{};
    std::bitset<256> TextKeys;
    Point TextCaret{};
    float TextLineHeight{};
    bool TextAnnounced{};
    bool TextCommand{};
    bool TextProduced{};
    NSCursor* Cursor{};
    NSTimeInterval InputFocusSince{};
    std::optional<NSRect> WindowedContent;
    bool Resizable{};
    bool InNativeOperation{};
    bool CursorVisible{true};
    bool CursorHidden{};
    bool PointerDelivered{};
    ContentDrag Drag;
    PendingPointerRelease PendingPointer;

    [[nodiscard]] bool IsOwner() const noexcept;
    [[nodiscard]] Status CheckIdle() const noexcept;
    [[nodiscard]] Status CheckOpen() const noexcept;
    [[nodiscard]] Status Create(const Settings& settings);
    [[nodiscard]] PG_WINDOW_API Status Refresh();
    [[nodiscard]] Status Dispatch(std::chrono::milliseconds maximum);
    void ApplyInitialFullscreen();
    void ApplyMode(std::uint64_t token, Mode target);
    void ToggleNativeFullscreen(Mode target);
    void NativeModeWillChange(Mode target);
    void NativeModeDidChange(Mode target, bool succeeded);
    [[nodiscard]] PG_WINDOW_API NSView* MakeContentView(NSRect frame);
    [[nodiscard]] PG_WINDOW_API PanguMacTextClient* MakeTextClient();
    void DetachContentView() const;
    void SendInput(const NativeSample& sample);
    [[nodiscard]] bool AcceptsInput(NSEvent* event) const;
    [[nodiscard]] bool AcceptsTextInput() const;
    [[nodiscard]] bool HasMarkedText() const;
    [[nodiscard]] bool InterpretTextKey(NSEvent* event);
    void SendText(TextSample sample);
    PG_WINDOW_API void ResetTextInput();
    void DispatchEvent(NSEvent* event);
    [[nodiscard]] Status ApplyCapture(bool enabled, bool allowDeferred);
    [[nodiscard]] Status ApplyRelative(bool enabled, bool allowDeferred);
    void RequestPointerRelease();
    [[nodiscard]] Status ReleasePointer();
    [[nodiscard]] bool RetryPointerRelease(bool closing = false);
    [[nodiscard]] Status ClosePointer();
    void UpdateCursor();
    void Release();
};
} // namespace pg::window::detail
