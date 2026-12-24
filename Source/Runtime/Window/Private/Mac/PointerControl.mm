#include "PointerControl.h"
#include "WindowState.h"

#import <CoreGraphics/CGRemoteOperation.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

@interface PanguMacMouseAssociation : NSObject
+ (BOOL)setConnected:(BOOL)connected;
@end

@implementation PanguMacMouseAssociation
+ (BOOL)setConnected:(BOOL)connected
{
    return CGAssociateMouseAndMouseCursorPosition(static_cast<boolean_t>(connected == YES)) == kCGErrorSuccess ? YES
                                                                                                               : NO;
}
@end

namespace pg::window::detail
{
namespace
{
NSCursor* SymbolCursor(NSString* name)
{
    NSImage* const image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    return image == nil ? nil
                        : [[NSCursor alloc] initWithImage:image
                                                  hotSpot:NSMakePoint(image.size.width / 2, image.size.height / 2)];
}

NSCursor* ShapeCursor(CursorShape shape)
{
    using enum CursorShape;
    switch (shape)
    {
    case kArrow:
        return NSCursor.arrowCursor;
    case kText:
        return NSCursor.IBeamCursor;
    case kHand:
        return NSCursor.pointingHandCursor;
    case kResizeHorizontal:
        if (@available(macOS 15, *))
        {
            return NSCursor.columnResizeCursor;
        }
        return NSCursor.resizeLeftRightCursor;
    case kResizeVertical:
        if (@available(macOS 15, *))
        {
            return NSCursor.rowResizeCursor;
        }
        return NSCursor.resizeUpDownCursor;
    case kResizeNwSe:
    {
        if (@available(macOS 15, *))
        {
            return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopLeft
                                              inDirections:NSCursorFrameResizeDirectionsAll];
        }
        static NSCursor* const kCursor = SymbolCursor(@"arrow.up.left.and.arrow.down.right");
        return kCursor;
    }
    case kResizeNeSw:
    {
        if (@available(macOS 15, *))
        {
            return [NSCursor frameResizeCursorFromPosition:NSCursorFrameResizePositionTopRight
                                              inDirections:NSCursorFrameResizeDirectionsAll];
        }
        static NSCursor* const kCursor = SymbolCursor(@"arrow.up.right.and.arrow.down.left");
        return kCursor;
    }
    case kForbidden:
        return NSCursor.operationNotAllowedCursor;
    }
    return nil;
}

bool CanReceivePointer(NSWindow* handle)
{
    return NSApp.active == YES && handle.keyWindow == YES && handle.visible == YES;
}

bool PointerInView(NSView* view, NSWindow* handle)
{
    const NSPoint location = [view convertPoint:handle.mouseLocationOutsideOfEventStream fromView:nil];
    return NSMouseInRect(location, view.visibleRect, view.flipped) == YES;
}

bool AssociateMouse(bool connected) { return [PanguMacMouseAssociation setConnected:connected ? YES : NO] == YES; }

DetachedPointerRecovery& ClosedPointerRecovery()
{
    static DetachedPointerRecovery recovery;
    return recovery;
}

NSTimer* __strong& ClosedPointerTimer()
{
    static NSTimer* timer{};
    return timer;
}

// 此路径在 AppKit 主线程执行。定时器只持有进程恢复责任。
bool RecoverClosedPointer()
{
    auto& recovery = ClosedPointerRecovery();
    if (!recovery.NeedsRecovery())
    {
        return true;
    }
    if (!recovery.Try(AssociateMouse))
    {
        return false;
    }
    auto& timer = ClosedPointerTimer();
    [timer invalidate];
    timer = nil;
    return true;
}

void PausePointerRecovery()
{
    constexpr std::chrono::milliseconds kRecoveryInterval{10};
    std::this_thread::sleep_for(kRecoveryInterval);
}

void RecoverClosedPointerAtExit()
{
    // 宿主的 main 返回后不再驱动 AppKit，最后一轮只调用 Core Graphics。
    @autoreleasepool
    {
        const auto recover = [] { return ClosedPointerRecovery().Try(AssociateMouse); };
        if (!RetryPointerWithinBudget(recover, PausePointerRecovery))
        {
            std::fputs("Pangu Window (macOS): 进程退出前仍无法重新关联鼠标与光标。\n", stderr);
        }
    }
}

void DeferClosedPointerRecovery()
{
    ClosedPointerRecovery().Take();
    static const int kExitRegistration = std::atexit(RecoverClosedPointerAtExit);
    if (kExitRegistration != 0)
    {
        std::fputs("Pangu Window (macOS): 无法注册退出时的鼠标关联恢复。\n", stderr);
    }
    auto& timer = ClosedPointerTimer();
    if (timer == nil)
    {
        constexpr NSTimeInterval kRecoveryInterval = 0.05;
        timer = [NSTimer timerWithTimeInterval:kRecoveryInterval
                                       repeats:YES
                                         block:^(NSTimer*) {
                                           static_cast<void>(RecoverClosedPointer());
                                         }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    }
}
} // namespace

void WindowState::UpdateCursor()
{
    const bool active = CanReceivePointer(Handle) && !Actual.Minimized;
    const bool within = active && PointerInView(View, Handle);
    const bool hidden = active && (Actual.Relative || (!CursorVisible && (within || Actual.Captured)));
    if (hidden != CursorHidden)
    {
        if (hidden)
        {
            [NSCursor hide];
        }
        else
        {
            [NSCursor unhide];
        }
        CursorHidden = hidden;
    }
    if (within && !hidden)
    {
        [Cursor set];
    }
}

Status WindowState::ApplyCapture(bool enabled, bool allowDeferred)
{
    if (PendingPointer.Scope && (enabled || PendingPointer.Scope == PointerReleaseScope::kAll))
    {
        return !enabled && allowDeferred ? Status{} : Fail(Failure::kBusy);
    }
    const auto result = SetLocalCapture(Actual, enabled, CanReceivePointer(Handle));
    UpdateCursor();
    return result;
}

Status WindowState::ApplyRelative(bool enabled, bool allowDeferred)
{
    if (!enabled)
    {
        if (allowDeferred)
        {
            PendingPointer.Request(PointerReleaseScope::kRelative);
            static_cast<void>(RetryPointerRelease());
            return {};
        }
        return PendingPointer.ReleaseRelativeNow(*this, CursorVisible, AssociateMouse,
                                                 [this](bool) { UpdateCursor(); });
    }
    if (PendingPointer.Scope || !RecoverClosedPointer())
    {
        return Fail(Failure::kBusy);
    }
    // Core Graphics 固定绝对位置，停驻点应继续收到本窗口的指针事件。
    const bool available = CanReceivePointer(Handle) && PointerInView(View, Handle);
    const auto result = SetRelativeMode(Actual, true, available, AssociateMouse);
    UpdateCursor();
    return result;
}

void WindowState::RequestPointerRelease()
{
    PendingPointer.Request(PointerReleaseScope::kAll);
    static_cast<void>(RetryPointerRelease());
}

Status WindowState::ReleasePointer()
{
    RequestPointerRelease();
    return PendingPointer.Scope ? Fail(Failure::kNative) : Status{};
}

bool WindowState::RetryPointerRelease(bool closing)
{
    if (!PendingPointer.Scope)
    {
        static_cast<void>(RecoverClosedPointer());
        return true;
    }
    const auto onRelease = [this](bool lost)
    {
        if (lost)
        {
            Drag.Reset();
        }
        UpdateCursor();
    };
    return PendingPointer.Try(*this, CursorVisible, AssociateMouse, onRelease, closing);
}

Status WindowState::ClosePointer()
{
    PendingPointer.Request(PointerReleaseScope::kAll);
    // 保持原生窗口有效，先完成一轮有界同步恢复。
    if (RetryPointerWithinBudget([this] { return RetryPointerRelease(true); }, PausePointerRecovery))
    {
        return RetryPointerWithinBudget(RecoverClosedPointer, PausePointerRecovery) ? Status{}
                                                                                    : Fail(Failure::kPointerRecovery);
    }
    DeferClosedPointerRecovery();
    // 进程接管关联恢复后，释放本窗口的 hide 和原生资源。
    Actual.Captured = false;
    Actual.Relative = false;
    CursorVisible = true;
    UpdateCursor();
    std::fputs("Pangu Window (macOS): 关窗时鼠标重关联超出同步重试上限，将继续恢复。\n", stderr);
    return Fail(Failure::kPointerRecovery);
}
} // namespace pg::window::detail

namespace pg::window
{
Status Window::SetCursor(CursorShape shape, bool visible)
{
    @autoreleasepool
    {
        if (const auto open = State->CheckOpen(); !open)
        {
            return open;
        }
        NSCursor* const cursor = detail::ShapeCursor(shape);
        if (cursor == nil)
        {
            return detail::Fail(detail::Failure::kUnsupported);
        }
        if (State->Cursor != cursor)
        {
            State->Cursor = cursor;
            [State->Handle invalidateCursorRectsForView:State->View];
        }
        State->CursorVisible = visible;
        State->UpdateCursor();
        return {};
    }
}
} // namespace pg::window
