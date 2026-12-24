#include "ContentView.h"
#include "NativeView.h"
#include "PointerControl.h"
#include "WindowState.h"

#import <Carbon/Carbon.h>

#include <cstdint>
#include <utility>

namespace pg::window::detail
{
namespace
{
char32_t FirstScalar(NSString* characters)
{
    if (characters.length == 0)
    {
        return U'\0';
    }
    const char32_t first = [characters characterAtIndex:0];
    if (first >= 0xd800 && first <= 0xdbff && characters.length > 1)
    {
        const char32_t second = [characters characterAtIndex:1];
        if (second >= 0xdc00 && second <= 0xdfff)
        {
            return 0x10000 + ((first - 0xd800) << 10U) + (second - 0xdc00);
        }
    }
    // AppKit 以私用区字符编码功能键，逻辑命名由物理键映射提供。
    if (first < 0x20 || first == 0x7f || (first >= 0xd800 && first <= 0xdfff) || (first >= 0xf700 && first <= 0xf8ff))
    {
        return U'\0';
    }
    return first;
}

void SendKey(WindowState* state, NSEvent* event, KeyAction action)
{
    if (state == nullptr || !state->AcceptsInput(event))
    {
        return;
    }
    char32_t character{};
    const bool consumed = action == KeyAction::kDown && state->InterpretTextKey(event);
    if (action == KeyAction::kUp && event.keyCode < state->TextKeys.size())
    {
        state->TextKeys.reset(event.keyCode);
    }
    if (action != KeyAction::kModifiers)
    {
        character = FirstScalar(event.characters);
        if (character == U'\0')
        {
            character = FirstScalar(event.charactersIgnoringModifiers);
        }
    }
    state->SendInput(KeySample{
        .Code = event.keyCode,
        .Action = action,
        .Modifiers = event.modifierFlags,
        .Character = character,
        .Repeat = action == KeyAction::kDown && event.ARepeat == YES,
        .ConsumedByIme = consumed,
    });
    if (action == KeyAction::kDown && event.keyCode == kVK_Escape && event.ARepeat == NO && !consumed)
    {
        state->RequestPointerRelease();
    }
}

Point ToPoint(NSPoint point) { return {.X = static_cast<float>(point.x), .Y = static_cast<float>(point.y)}; }

PointerPhase Phase(NSEventType type)
{
    switch (type)
    {
    case NSEventTypeLeftMouseDown:
    case NSEventTypeRightMouseDown:
    case NSEventTypeOtherMouseDown:
        return PointerPhase::kDown;
    case NSEventTypeLeftMouseDragged:
    case NSEventTypeRightMouseDragged:
    case NSEventTypeOtherMouseDragged:
        return PointerPhase::kDrag;
    case NSEventTypeLeftMouseUp:
    case NSEventTypeRightMouseUp:
    case NSEventTypeOtherMouseUp:
        return PointerPhase::kUp;
    default:
        return PointerPhase::kUntracked;
    }
}

bool IsMotion(NSEventType type)
{
    return type == NSEventTypeMouseMoved || type == NSEventTypeLeftMouseDragged ||
           type == NSEventTypeRightMouseDragged || type == NSEventTypeOtherMouseDragged;
}

void SendPointer(WindowState* state, NSEvent* event)
{
    if (state == nullptr || !state->AcceptsInput(event))
    {
        return;
    }
    const auto type = event.type;
    const auto phase = Phase(type);
    const bool button = phase == PointerPhase::kDown || phase == PointerPhase::kUp;
    const bool motion = IsMotion(type);
    const bool scroll = type == NSEventTypeScrollWheel;
    if (!(button || motion || scroll))
    {
        return;
    }
    const NSInteger number = phase == PointerPhase::kUntracked ? 0 : event.buttonNumber;
    if (!std::in_range<std::uint32_t>(number))
    {
        return;
    }
    const auto index = static_cast<std::uint32_t>(number);
    const auto location = [state->View convertPoint:event.locationInWindow fromView:nil];
    const bool inside = NSMouseInRect(location, state->View.visibleRect, state->View.flipped) == YES;
    if (!state->Drag.Accept(phase, index, inside))
    {
        return;
    }
    state->PointerDelivered = true;
    if (motion || !state->Actual.Relative)
    {
        const auto bounds = state->View.bounds;
        const Point delta =
            motion ? Point{.X = static_cast<float>(event.deltaX), .Y = static_cast<float>(event.deltaY)} : Point{};
        // 绝对位置是 AppKit 点，NSEvent 的移动增量已是右/下为正。
        state->SendInput(PointerMotion{
            .Position = ContentPoint(ToPoint(location), ToPoint(bounds.origin), static_cast<float>(bounds.size.height)),
            .Delta = delta,
        });
    }
    if (button)
    {
        state->SendInput(PointerButton{.Number = index, .Down = phase == PointerPhase::kDown});
    }
    else if (scroll)
    {
        const bool precise = event.hasPreciseScrollingDeltas == YES;
        state->SendInput(PointerScroll{
            .Delta =
                {
                    .X = static_cast<float>(precise ? event.scrollingDeltaX : event.deltaX),
                    .Y = static_cast<float>(precise ? event.scrollingDeltaY : event.deltaY),
                },
        });
    }
}
} // namespace
} // namespace pg::window::detail

@implementation PanguMacContentView
{
    pg::window::detail::WindowState* State;
    NSTrackingArea* Tracking;
}

- (instancetype)initWithFrame:(NSRect)frame state:(pg::window::detail::WindowState*)state
{
    self = [super initWithFrame:frame];
    if (self != nil)
    {
        State = state;
    }
    return self;
}

- (pg::window::detail::WindowState*)windowState
{
    return State;
}

- (void)detach
{
    State = nullptr;
    if (Tracking != nil)
    {
        [self removeTrackingArea:Tracking];
        Tracking = nil;
    }
}

- (BOOL)acceptsFirstResponder
{
    return YES;
}

- (BOOL)resignFirstResponder
{
    const BOOL resigned = [super resignFirstResponder];
    if (resigned == YES && State != nullptr)
    {
        State->ResetTextInput();
    }
    return resigned;
}

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (Tracking != nil)
    {
        [self removeTrackingArea:Tracking];
        Tracking = nil;
    }
    if (State != nullptr)
    {
        Tracking = [[NSTrackingArea alloc]
            initWithRect:NSZeroRect
                 options:NSTrackingMouseEnteredAndExited | NSTrackingInVisibleRect | NSTrackingActiveInKeyWindow
                   owner:self
                userInfo:nil];
        [self addTrackingArea:Tracking];
    }
}

- (void)resetCursorRects
{
    [super resetCursorRects];
    if (State != nullptr && State->Cursor != nil)
    {
        [self addCursorRect:self.visibleRect cursor:State->Cursor];
    }
}

- (void)mouseEntered:(NSEvent*)event
{
    static_cast<void>(event);
    if (State != nullptr)
    {
        State->UpdateCursor();
    }
}

- (void)mouseExited:(NSEvent*)event
{
    [self mouseEntered:event];
}

- (void)keyDown:(NSEvent*)event
{
    pg::window::detail::SendKey(State, event, pg::window::detail::KeyAction::kDown);
}

- (void)keyUp:(NSEvent*)event
{
    pg::window::detail::SendKey(State, event, pg::window::detail::KeyAction::kUp);
}

- (void)flagsChanged:(NSEvent*)event
{
    pg::window::detail::SendKey(State, event, pg::window::detail::KeyAction::kModifiers);
}

- (void)mouseMoved:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)mouseDown:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)mouseUp:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)mouseDragged:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)rightMouseDown:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)rightMouseUp:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)rightMouseDragged:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)otherMouseDown:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)otherMouseUp:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)otherMouseDragged:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
- (void)scrollWheel:(NSEvent*)event
{
    pg::window::detail::SendPointer(State, event);
}
@end

namespace pg::window::detail
{
NativeEventSink::~NativeEventSink() = default;

NSView* WindowState::MakeContentView(NSRect frame)
{
    return [[PanguMacContentView alloc] initWithFrame:frame state:this];
}

void WindowState::DetachContentView() const { [static_cast<PanguMacContentView*>(View) detach]; }

void WindowState::SendInput(const NativeSample& sample)
{
    if (NativeSink == nullptr || InCallback || InModalDialog)
    {
        return;
    }
    InCallback = true;
    Record(NativeSink->OnMessage({.Sample = sample, .Actual = Actual}));
    InCallback = false;
}

bool WindowState::AcceptsInput(NSEvent* event) const
{
    return Actual.Id != 0 && Actual.Focused && !Actual.Minimized && !InModalDialog && !InCallback &&
           NSApp.active == YES && Handle.keyWindow == YES && event.window == Handle &&
           event.timestamp >= InputFocusSince;
}

void WindowState::DispatchEvent(NSEvent* event)
{
    if (event.type == NSEventTypeKeyDown && event.keyCode == kVK_ANSI_S &&
        (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0 && AcceptsInput(event) &&
        HasMarkedText())
    {
        // AppKit 在 keyDown 前检查菜单快捷键。组合中的保存键由输入法会话截获。
        SendKey(this, event, KeyAction::kDown);
        return;
    }
    PointerDelivered = false;
    [NSApp sendEvent:event];
    if (PointerDelivered || !(Actual.Captured || Actual.Relative) || !AcceptsInput(event))
    {
        return;
    }
    // 先让 AppKit 分派原生装饰事件，只补发内容区已开始而未送达 View 的拖动。
    const auto phase = Phase(event.type);
    if (phase != PointerPhase::kUntracked && std::in_range<std::uint32_t>(event.buttonNumber) &&
        Drag.Continues(phase, static_cast<std::uint32_t>(event.buttonNumber)))
    {
        SendPointer(this, event);
    }
}
} // namespace pg::window::detail
