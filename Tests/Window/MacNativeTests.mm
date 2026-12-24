#include <Clipboard.h>
#include <ContentView.h>
#include <NativeView.h>
#include <PointerControl.h>
#include <WindowState.h>
#include <gtest/gtest.h>

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <objc/runtime.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

@interface PanguTestTextPasteboard : NSObject <PanguMacTextPasteboard>
@end

@implementation PanguTestTextPasteboard
{
    NSString* Text;
}

- (NSInteger)clearContents
{
    Text = nil;
    return 1;
}

- (BOOL)setString:(NSString*)text forType:(NSPasteboardType)type
{
    if (![type isEqualToString:NSPasteboardTypeString])
    {
        return NO;
    }
    Text = [text copy];
    return YES;
}

- (NSString*)stringForType:(NSPasteboardType)type
{
    return [type isEqualToString:NSPasteboardTypeString] ? Text : nil;
}
@end

@interface PanguTestTextApplication : NSObject
- (BOOL)isActive;
@end

@implementation PanguTestTextApplication
- (BOOL)isActive
{
    return YES;
}
@end

@interface PanguTestTextWindow : NSObject
{
    CGFloat BackingScaleFactor;
}
@property(nonatomic, strong) NSResponder* firstResponder;
@property(nonatomic) CGFloat backingScaleFactor;
- (BOOL)isKeyWindow;
- (BOOL)isMiniaturized;
- (BOOL)isVisible;
- (NSRect)convertRectToScreen:(NSRect)rect;
@end

@implementation PanguTestTextWindow
@synthesize backingScaleFactor = BackingScaleFactor;

- (BOOL)isKeyWindow
{
    return YES;
}

- (BOOL)isMiniaturized
{
    return NO;
}

- (BOOL)isVisible
{
    return NO;
}

- (NSRect)convertRectToScreen:(NSRect)rect
{
    return NSOffsetRect(rect, 100, -50);
}
@end

@interface PanguTestTextContext : NSObject
{
    NSUInteger CoordinateInvalidations;
}
@property(nonatomic, strong) id<NSTextInputClient> client;
@property(nonatomic) NSUInteger coordinateInvalidations;
- (void)discardMarkedText;
- (void)deactivate;
- (void)invalidateCharacterCoordinates;
@end

@implementation PanguTestTextContext
@synthesize coordinateInvalidations = CoordinateInvalidations;

- (void)discardMarkedText
{
    [self.client unmarkText];
    [self.client insertText:@"迟到" replacementRange:NSMakeRange(NSNotFound, 0)];
}

- (void)deactivate
{
}

- (void)invalidateCharacterCoordinates
{
    ++self.coordinateInvalidations;
}
@end

namespace pg::window
{
namespace
{
using namespace std::chrono_literals;

TEST(MacNative, IsolatedClipboard)
{
    @autoreleasepool
    {
        PanguTestTextPasteboard* const pasteboard = [PanguTestTextPasteboard new];
        const std::string original = "中😀文\n";
        EXPECT_TRUE(detail::WritePasteboardText(pasteboard, original));
        const auto roundTrip = detail::ReadPasteboardText(pasteboard);
        EXPECT_EQ(roundTrip, original);
        EXPECT_FALSE(detail::WritePasteboardText(pasteboard, "\xff"));
        EXPECT_EQ(detail::ReadPasteboardText(pasteboard), original);
        EXPECT_TRUE(detail::WritePasteboardText(pasteboard, ""));
        EXPECT_EQ(detail::ReadPasteboardText(pasteboard), std::string{});
    }
}

class RecordingSink final : public detail::NativeEventSink
{
public:
    Status OnWindow(const WindowEvent& event) override
    {
        Events.push_back(event);
        return {};
    }

    Status OnMessage(const detail::NativeMessage& message) override
    {
        Input.push_back(message);
        return {};
    }

    [[nodiscard]] auto Count(EventKind kind) const { return std::ranges::count(Events, kind, &WindowEvent::Kind); }

    [[nodiscard]] std::optional<Confirmation> FindConfirmation(std::uint64_t token) const
    {
        for (const auto& event : Events)
        {
            if (event.Ack && event.Ack->Token == token)
            {
                return event.Ack;
            }
        }
        return std::nullopt;
    }

    std::vector<WindowEvent> Events;
    std::vector<detail::NativeMessage> Input;
};

class ScopedTextFocus final
{
public:
    explicit ScopedTextFocus(detail::WindowState& state)
        : State(state)
    {
        Handle.firstResponder = State.View;
        State.Handle = static_cast<NSWindow*>(static_cast<id>(Handle));
        NSApp = static_cast<NSApplication*>(static_cast<id>(Application));
    }

    ~ScopedTextFocus()
    {
        NSApp = Previous;
        State.Handle = nil;
    }

    ScopedTextFocus(const ScopedTextFocus&) = delete;
    ScopedTextFocus& operator=(const ScopedTextFocus&) = delete;
    ScopedTextFocus(ScopedTextFocus&&) = delete;
    ScopedTextFocus& operator=(ScopedTextFocus&&) = delete;

private:
    detail::WindowState& State;
    NSApplication* Previous{NSApp};
    PanguTestTextApplication* Application{[PanguTestTextApplication new]};
    PanguTestTextWindow* Handle{[PanguTestTextWindow new]};
};

TEST(MacNative, TextCallbacks)
{
    using detail::TextAction;
    using detail::TextSample;
    @autoreleasepool
    {
        RecordingSink sink;
        detail::WindowState state;
        state.Actual = {.Id = 1, .Focused = true};
        state.NativeSink = &sink;
        state.View = state.MakeContentView(NSZeroRect);
        const ScopedTextFocus focus(state);
        state.TextSession = 1;
        PanguMacTextClient* const client = state.MakeTextClient();
        state.TextClient = client;
        PanguTestTextContext* const context = [PanguTestTextContext new];
        context.client = client;
        state.TextContext = static_cast<NSTextInputContext*>(static_cast<id>(context));

        constexpr NSRange kAutomatic{.location = NSNotFound, .length = 0};
        const auto mark = [&]
        {
            [client setMarkedText:@"中😀文" selectedRange:NSMakeRange(4, 0) replacementRange:kAutomatic];
            EXPECT_EQ([client hasMarkedText], YES);
            sink.Input.clear();
        };
        const auto expect = [&](TextAction action, std::string_view text)
        {
            ASSERT_EQ(sink.Input.size(), 1U);
            const auto* sample = std::get_if<TextSample>(&sink.Input.front().Sample);
            ASSERT_NE(sample, nullptr);
            EXPECT_EQ(sample->Action, action);
            EXPECT_EQ(sample->Text, text);
            EXPECT_EQ(sample->Session, 1U);
        };

        mark();
        [client unmarkText];
        [client unmarkText];
        expect(TextAction::kCommit, "中😀文");

        mark();
        [client insertText:@"确认" replacementRange:kAutomatic];
        [client unmarkText];
        expect(TextAction::kCommit, "确认");

        mark();
        [client doCommandBySelector:@selector(cancelOperation:)];
        [client unmarkText];
        expect(TextAction::kCancel, "");

        mark();
        [client setMarkedText:@"" selectedRange:NSMakeRange(0, 0) replacementRange:kAutomatic];
        [client unmarkText];
        expect(TextAction::kCancel, "");

        mark();
        state.ResetTextInput();
        EXPECT_TRUE(sink.Input.empty());
        EXPECT_EQ([client hasMarkedText], NO);

        state.TextSession = 2;
        PanguMacTextClient* const next = state.MakeTextClient();
        state.TextClient = next;
        [next setMarkedText:@"新" selectedRange:NSMakeRange(1, 0) replacementRange:kAutomatic];
        sink.Input.clear();

        // 分别模拟旧上下文的客户端回调，以及投递到复用内容视图的无会话回调。
        [client insertText:@"旧" replacementRange:kAutomatic];
        [client unmarkText];
        auto* const view = static_cast<PanguMacContentView*>(state.View);
        [view insertText:@"旧" replacementRange:kAutomatic];
        [view setMarkedText:@"旧" selectedRange:NSMakeRange(1, 0) replacementRange:kAutomatic];
        [view unmarkText];
        [view doCommandBySelector:@selector(cancelOperation:)];
        EXPECT_TRUE(sink.Input.empty());
        EXPECT_EQ([next hasMarkedText], YES);
        [next unmarkText];
        ASSERT_EQ(sink.Input.size(), 1U);
        const auto* committed = std::get_if<TextSample>(&sink.Input.front().Sample);
        ASSERT_NE(committed, nullptr);
        EXPECT_EQ(committed->Action, TextAction::kCommit);
        EXPECT_EQ(committed->Text, "新");
        EXPECT_EQ(committed->Session, 2U);
        state.ResetTextInput();
    }
}

TEST(MacNative, TextCandidateCoordinates)
{
    @autoreleasepool
    {
        detail::WindowState state;
        state.Actual = {.Id = 1, .Focused = true};
        state.View = state.MakeContentView(NSMakeRect(0, 0, 200, 100));
        const ScopedTextFocus focus(state);

        state.TextSession = 1;
        PanguMacTextClient* const old = state.MakeTextClient();
        state.TextClient = old;
        state.ResetTextInput();

        state.TextSession = 2;
        state.TextCaret = {.X = 12, .Y = 25};
        state.TextLineHeight = 14;
        PanguMacTextClient* const current = state.MakeTextClient();
        state.TextClient = current;
        [current setMarkedText:@"中😀文" selectedRange:NSMakeRange(3, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
        const NSRange requested = NSMakeRange(1, 2);
        const NSRange unavailable = NSMakeRange(NSNotFound, 0);
        NSRange actual = unavailable;
        const NSRect screen = [current firstRectForCharacterRange:requested actualRange:&actual];
        EXPECT_TRUE(NSEqualRects(screen, NSMakeRect(112, 11, 1, 14)));
        EXPECT_TRUE(NSEqualRanges(actual, requested));

        const NSRect oldRect = [old firstRectForCharacterRange:requested actualRange:&actual];
        EXPECT_TRUE(NSEqualRects(oldRect, NSZeroRect));
        EXPECT_TRUE(NSEqualRanges(actual, unavailable));

        // 复用视图无法辨认查询来自哪个会话，旧请求不得得到新控件的候选位置。
        auto* const view = static_cast<PanguMacContentView*>(state.View);
        actual = requested;
        const NSRect viewRect = [view firstRectForCharacterRange:requested actualRange:&actual];
        EXPECT_TRUE(NSEqualRects(viewRect, NSZeroRect));
        EXPECT_TRUE(NSEqualRanges(actual, unavailable));
        state.ResetTextInput();
    }
}

TEST(MacNative, TextCandidateCoordinatesInvalidateOnGeometryChange)
{
    @autoreleasepool
    {
        detail::WindowState state;
        state.Actual = {.Id = 1, .Content = {.Width = 200, .Height = 100}, .Scale = 1.F, .Focused = true};
        state.View = state.MakeContentView(NSMakeRect(0, 0, 200, 100));
        const ScopedTextFocus focus(state);
        auto* const handle = static_cast<PanguTestTextWindow*>(static_cast<id>(state.Handle));
        handle.backingScaleFactor = 1.0;
        state.TextSession = 1;
        state.TextClient = state.MakeTextClient();
        PanguTestTextContext* const context = [PanguTestTextContext new];
        context.client = state.TextClient;
        state.TextContext = static_cast<NSTextInputContext*>(static_cast<id>(context));

        ASSERT_TRUE(state.Refresh());
        EXPECT_EQ(context.coordinateInvalidations, 0U);

        [state.View setFrameSize:NSMakeSize(200, 120)];
        ASSERT_TRUE(state.Refresh());
        EXPECT_EQ(state.Actual.Content.Height, 120U);
        EXPECT_EQ(context.coordinateInvalidations, 1U);
        ASSERT_TRUE(state.Refresh());
        EXPECT_EQ(context.coordinateInvalidations, 1U);

        handle.backingScaleFactor = 2.0;
        ASSERT_TRUE(state.Refresh());
        EXPECT_EQ(state.Actual.Scale, 2.F);
        EXPECT_EQ(context.coordinateInvalidations, 2U);
        ASSERT_TRUE(state.Refresh());
        EXPECT_EQ(context.coordinateInvalidations, 2U);
        state.ResetTextInput();
    }
}

class ScopedMethodImplementation final
{
public:
    ScopedMethodImplementation(Method method, IMP replacement)
        : NativeMethod(method)
        , Original(method_setImplementation(method, replacement))
        , Replacement(replacement)
    {
    }

    ~ScopedMethodImplementation()
    {
        method_setImplementation(NativeMethod, Original);
        imp_removeBlock(Replacement);
    }

    ScopedMethodImplementation(const ScopedMethodImplementation&) = delete;
    ScopedMethodImplementation& operator=(const ScopedMethodImplementation&) = delete;
    ScopedMethodImplementation(ScopedMethodImplementation&&) = delete;
    ScopedMethodImplementation& operator=(ScopedMethodImplementation&&) = delete;

private:
    Method NativeMethod{};
    IMP Original{};
    IMP Replacement{};
};

template <typename Predicate>
bool WaitUntil(Window& window, const Predicate& ready)
{
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!ready())
    {
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return false;
        }
        if (const auto waited = window.Wait(16ms); !waited)
        {
            ADD_FAILURE() << "AppKit 等待失败";
            return false;
        }
    }
    return true;
}

bool SendCommandKey(NSWindow* window, NSString* key, unsigned short keyCode)
{
    NSEvent* const event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                            location:NSZeroPoint
                                       modifierFlags:NSEventModifierFlagCommand
                                           timestamp:0
                                        windowNumber:window.windowNumber
                                             context:nil
                                          characters:key
                         charactersIgnoringModifiers:key
                                           isARepeat:NO
                                             keyCode:keyCode];
    return event != nil && [NSApp.mainMenu performKeyEquivalent:event] == YES;
}

TEST(MacNative, ActivationPolicyFailureAllowsRetry)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        NSApplication* const application = NSApplication.sharedApplication;
        ASSERT_NE(application, nil);
        ASSERT_TRUE([application setActivationPolicy:NSApplicationActivationPolicyAccessory]);
        auto* const setter = class_getInstanceMethod(application.class, @selector(setActivationPolicy:));
        ASSERT_NE(setter, nullptr);
        __block int attempts{};
        const IMP reject = imp_implementationWithBlock(^BOOL(NSApplication*, NSApplicationActivationPolicy policy) {
          EXPECT_EQ(policy, NSApplicationActivationPolicyRegular);
          ++attempts;
          return NO;
        });
        ASSERT_NE(reject, nullptr);
        const Settings settings;
        const IMP original = method_setImplementation(setter, reject);
        const auto firstAttempt = window.Open(settings, Role::kGame, sink);
        method_setImplementation(setter, original);
        EXPECT_TRUE(imp_removeBlock(reject));

        EXPECT_EQ(attempts, 1);
        ASSERT_FALSE(firstAttempt);
        EXPECT_EQ(firstAttempt.error(), detail::Fail(detail::Failure::kNative).error());
        EXPECT_EQ(window.Current().Id, 0U);
        EXPECT_EQ(detail::BorrowNative(window).View, nullptr);
        EXPECT_EQ(detail::BorrowNative(window).Layer, nullptr);
        EXPECT_TRUE(sink.Events.empty());

        ASSERT_TRUE(window.Open(settings, Role::kGame, sink));
        EXPECT_EQ(application.activationPolicy, NSApplicationActivationPolicyRegular);
        EXPECT_NE(window.Current().Id, 0U);
        EXPECT_NE(detail::BorrowNative(window).Layer, nullptr);
    }
}

TEST(MacNative, MainThreadAndSinglePump)
{
    RecordingSink sink;
    Window window;
    struct WorkerResult
    {
        Status Open;
        Status Pump;
        Status Wait;
        Status Close;
        Metrics Current;
        detail::NativeView Native;
    };
    WorkerResult worker;
    const Settings settings;
    std::thread thread(
        [&]
        {
            worker.Open = window.Open(settings, Role::kGame, sink);
            worker.Pump = window.Pump();
            worker.Wait = window.Wait(0ms);
            worker.Close = window.Close();
            worker.Current = window.Current();
            worker.Native = detail::BorrowNative(window);
        });
    thread.join();
    EXPECT_FALSE(worker.Open);
    EXPECT_FALSE(worker.Pump);
    EXPECT_FALSE(worker.Wait);
    EXPECT_FALSE(worker.Close);
    EXPECT_EQ(worker.Current.Id, 0U);
    EXPECT_EQ(worker.Native.View, nullptr);
    EXPECT_EQ(worker.Native.Layer, nullptr);

    ASSERT_TRUE(window.Open({}, Role::kGame, sink));
    Window second;
    EXPECT_FALSE(second.Open({}, Role::kEditor, sink));
    EXPECT_TRUE(window.Pump());
}

TEST(MacNative, IdleWaitWakesOnAppKitEvent)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        ASSERT_TRUE(window.Open({}, Role::kGame, sink));
        ASSERT_TRUE(window.Pump());
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        NSWindow* const handle = view.window;
        ASSERT_NE(handle, nil);
        __block bool fired{};
        void (^const wakeWindow)(NSTimer*) = ^(NSTimer*) {
          // 关闭请求被拦截，显式投递事件唤醒 nextEventMatchingMask。
          NSEvent* const wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                                   location:NSZeroPoint
                                              modifierFlags:0
                                                  timestamp:0.0
                                               windowNumber:0
                                                    context:nil
                                                    subtype:0
                                                      data1:0
                                                      data2:0];
          if (wake != nil)
          {
              fired = true;
              [handle performClose:nil];
              [NSApp postEvent:wake atStart:YES];
          }
        };
        constexpr auto kMaximumWait = 1s;
        const auto limit = std::chrono::steady_clock::now() + 2s;
        while (!fired && std::chrono::steady_clock::now() < limit)
        {
            // 其他 AppKit 事件可能先唤醒，逐次重新定时，使唤醒来自同一次阻塞。
            NSTimer* const timer = [NSTimer timerWithTimeInterval:0.03 repeats:NO block:wakeWindow];
            [NSRunLoop.mainRunLoop addTimer:timer forMode:NSDefaultRunLoopMode];
            const auto started = std::chrono::steady_clock::now();
            const auto waited = window.Wait(kMaximumWait);
            const auto elapsed = std::chrono::steady_clock::now() - started;
            [timer invalidate];
            ASSERT_TRUE(waited) << "AppKit 等待失败";
            if (fired)
            {
                EXPECT_GE(elapsed, 15ms);
                EXPECT_LT(elapsed, kMaximumWait);
            }
        }
        EXPECT_TRUE(fired);
        EXPECT_TRUE(std::ranges::any_of(sink.Events, [](const WindowEvent& event)
                                        { return event.Kind == EventKind::kCloseRequested; }));
        EXPECT_NE(window.Current().Id, 0U);
    }
}

TEST(MacNative, CloseAndReopenInvalidateNativeBorrowAndCallbacks)
{
    @autoreleasepool
    {
        RecordingSink firstSink;
        RecordingSink secondSink;
        Window window;
        Settings invalid;
        invalid.Title = "\xff";
        EXPECT_FALSE(window.Open(invalid, Role::kGame, firstSink));
        EXPECT_EQ(detail::BorrowNative(window).View, nullptr);
        ASSERT_TRUE(window.Open({}, Role::kGame, firstSink));
        const auto generation = window.Current().Id;
        ASSERT_NE(generation, 0U);
        const auto borrow = detail::BorrowNative(window);
        ASSERT_NE(borrow.View, nullptr);
        ASSERT_NE(borrow.Layer, nullptr);
        auto* const oldView = (__bridge NSView*)borrow.View;
        NSWindow* const oldWindow = oldView.window;
        id<NSWindowDelegate> const oldDelegate = oldWindow.delegate;
        ASSERT_NE(oldDelegate, nil);
        const NSRect backing = [oldView convertRectToBacking:oldView.bounds];
        EXPECT_EQ(window.Current().Framebuffer, detail::BackingSize(backing.size.width, backing.size.height));

        ASSERT_TRUE(window.Close());
        EXPECT_TRUE(window.Close());
        EXPECT_EQ(window.Current().Id, 0U);
        EXPECT_EQ(detail::BorrowNative(window).View, nullptr);
        EXPECT_EQ(detail::BorrowNative(window).Layer, nullptr);
        EXPECT_EQ(oldWindow.delegate, nil);
        ASSERT_FALSE(firstSink.Events.empty());
        EXPECT_EQ(firstSink.Events.back().Kind, EventKind::kSurfaceInvalidated);
        const auto firstEvents = firstSink.Events.size();

        ASSERT_TRUE(window.Open({}, Role::kEditor, secondSink));
        EXPECT_NE(window.Current().Id, generation);
        const auto secondEvents = secondSink.Events.size();
        EXPECT_FALSE([oldDelegate windowShouldClose:oldWindow]);
        [NSNotificationCenter.defaultCenter postNotificationName:NSViewFrameDidChangeNotification object:oldView];
        EXPECT_EQ(firstSink.Events.size(), firstEvents);
        EXPECT_EQ(secondSink.Events.size(), secondEvents);
    }
}

TEST(MacNative, FullscreenRoundTripsRestoreContentGeometry)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        const Settings settings{.Content = {.Width = 640, .Height = 360}};
        ASSERT_TRUE(window.Open(settings, Role::kGame, sink));
        EXPECT_EQ(window.Current().Content, settings.Content);
        EXPECT_TRUE(window.Supported().Display);
        EXPECT_TRUE(window.Supported().Size);
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        NSWindow* const handle = view.window;
        ASSERT_NE(handle, nil);

        ASSERT_TRUE(window.Apply(0, std::string{"AppKit Window"}));
        EXPECT_TRUE([handle.title isEqualToString:@"AppKit Window"]);
        EXPECT_FALSE(window.Apply(0, std::string{"\xff"}));
        const Extent resized{.Width = 680, .Height = 400};
        ASSERT_TRUE(window.Apply(4, resized));
        ASSERT_TRUE(sink.FindConfirmation(4));
        EXPECT_EQ(sink.FindConfirmation(4)->Outcome, Outcome::kSucceeded);
        EXPECT_EQ(sink.FindConfirmation(4)->Actual.Content, resized);
        for (const std::uint64_t enterToken : {10U, 20U})
        {
            SCOPED_TRACE(enterToken);
            // 移动并调整用户窗口，验证下次全屏以新几何为准。
            NSRect frame = handle.frame;
            frame.origin.x += 20.0;
            frame.size.width += 16.0;
            [handle setFrame:frame display:YES];
            ASSERT_TRUE(window.Pump());
            const auto windowed = window.Current();
            const NSRect saved = [handle contentRectForFrameRect:handle.frame];
            EXPECT_EQ(windowed.Content.Width, static_cast<std::uint32_t>(saved.size.width));

            ASSERT_TRUE(window.Apply(enterToken, Mode::kBorderless));
            const Extent other{.Width = 320, .Height = 240};
            ASSERT_TRUE(window.Apply(enterToken + 1, other));
            ASSERT_TRUE(sink.FindConfirmation(enterToken + 1));
            EXPECT_EQ(sink.FindConfirmation(enterToken + 1)->Outcome, Outcome::kFailed);

            ASSERT_TRUE(WaitUntil(window, [&] { return sink.FindConfirmation(enterToken).has_value(); }));
            EXPECT_EQ(sink.FindConfirmation(enterToken)->Outcome, Outcome::kSucceeded);
            EXPECT_EQ(sink.FindConfirmation(enterToken)->Actual.Display, Mode::kBorderless);
            EXPECT_EQ(window.Current().Display, Mode::kBorderless);
            EXPECT_FALSE(window.Apply(0, other));

            const auto exitToken = enterToken + 2;
            ASSERT_TRUE(window.Apply(exitToken, Mode::kWindowed));
            ASSERT_TRUE(WaitUntil(window, [&] { return sink.FindConfirmation(exitToken).has_value(); }));
            EXPECT_EQ(sink.FindConfirmation(exitToken)->Outcome, Outcome::kSucceeded);
            EXPECT_EQ(sink.FindConfirmation(exitToken)->Actual.Content, windowed.Content);
            EXPECT_EQ(window.Current().Display, Mode::kWindowed);
            EXPECT_TRUE(NSEqualRects([handle contentRectForFrameRect:handle.frame], saved));
        }
    }
}

TEST(MacNative, CapturedDragAndEscape)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        ASSERT_TRUE(window.Open({}, Role::kGame, sink));
        ASSERT_TRUE(WaitUntil(window, [&] { return window.Current().Focused; }));
        EXPECT_TRUE(window.Supported().Capture);
        EXPECT_TRUE(window.Supported().Relative);
        EXPECT_TRUE(window.Supported().Cursor);
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        NSWindow* const handle = view.window;
        ASSERT_NE(handle, nil);
        ASSERT_EQ(handle.firstResponder, view);
        ASSERT_TRUE(window.Apply(5, Capture{true}));
        ASSERT_TRUE(sink.FindConfirmation(5));
        EXPECT_EQ(sink.FindConfirmation(5)->Outcome, Outcome::kSucceeded);
        ASSERT_TRUE(window.Current().Captured);

        const auto queueMouse = [&](NSEventType type, NSPoint point)
        {
            NSEvent* const event = [NSEvent mouseEventWithType:type
                                                      location:[view convertPoint:point toView:nil]
                                                 modifierFlags:0
                                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                                  windowNumber:handle.windowNumber
                                                       context:nil
                                                   eventNumber:0
                                                    clickCount:1
                                                      pressure:0.0F];
            [NSApp postEvent:event atStart:NO];
        };
        const NSPoint titlebar = NSMakePoint(NSMidX(view.bounds), NSMaxY(view.bounds) + 8.0);
        queueMouse(NSEventTypeOtherMouseDown, titlebar);
        queueMouse(NSEventTypeOtherMouseUp, titlebar);
        ASSERT_TRUE(window.Pump());
        EXPECT_FALSE(std::ranges::any_of(sink.Input, [](const detail::NativeMessage& message)
                                         { return std::holds_alternative<detail::PointerButton>(message.Sample); }));

        queueMouse(NSEventTypeLeftMouseDown, NSMakePoint(20, 35));
        queueMouse(NSEventTypeLeftMouseDragged, NSMakePoint(-20, 35));
        queueMouse(NSEventTypeLeftMouseUp, NSMakePoint(-20, 35));
        ASSERT_TRUE(WaitUntil(window,
                              [&]
                              {
                                  return std::ranges::any_of(
                                      sink.Input,
                                      [](const detail::NativeMessage& message)
                                      {
                                          const auto* button = std::get_if<detail::PointerButton>(&message.Sample);
                                          return button != nullptr && !button->Down;
                                      });
                              }));
        EXPECT_TRUE(std::ranges::any_of(sink.Input,
                                        [](const detail::NativeMessage& message)
                                        {
                                            const auto* motion = std::get_if<detail::PointerMotion>(&message.Sample);
                                            return motion != nullptr && motion->Position.X == -20.0F;
                                        }));

        NSEvent* const escape = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                                 location:NSZeroPoint
                                            modifierFlags:0
                                                timestamp:NSProcessInfo.processInfo.systemUptime
                                             windowNumber:handle.windowNumber
                                                  context:nil
                                               characters:@"\x1b"
                              charactersIgnoringModifiers:@"\x1b"
                                                isARepeat:NO
                                                  keyCode:kVK_Escape];
        [NSApp postEvent:escape atStart:NO];
        ASSERT_TRUE(WaitUntil(window, [&] { return !window.Current().Captured; }));
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 1);
        ASSERT_TRUE(window.Apply(0, Capture{false}));
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 1);
    }
}

TEST(MacNative, RetriesRelativeReleaseAfterEscapeStopAndClose)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        ASSERT_TRUE(window.Open({}, Role::kGame, sink));
        ASSERT_TRUE(WaitUntil(window, [&] { return window.Current().Focused; }));
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        NSWindow* const handle = view.window;
        ASSERT_NE(handle, nil);
        Class const association = objc_lookUpClass("PanguMacMouseAssociation");
        ASSERT_NE(association, Nil);
        auto* const associate = class_getClassMethod(association, sel_registerName("setConnected:"));
        auto* const location = class_getInstanceMethod(handle.class, @selector(mouseLocationOutsideOfEventStream));
        ASSERT_NE(associate, nullptr);
        ASSERT_NE(location, nullptr);
        const NSPoint point = [view convertPoint:NSMakePoint(20, 35) toView:nil];
        const ScopedMethodImplementation mockLocation(location, imp_implementationWithBlock(^NSPoint(NSWindow*) {
                                                        return point;
                                                      }));
        __block int failures{};
        __block int attempts{};
        __block BOOL disconnected = NO;
        const ScopedMethodImplementation mockAssociate(associate, imp_implementationWithBlock(^BOOL(id, BOOL connect) {
                                                         if (connect == NO)
                                                         {
                                                             disconnected = YES;
                                                             return YES;
                                                         }
                                                         ++attempts;
                                                         if (failures > 0)
                                                         {
                                                             --failures;
                                                             return NO;
                                                         }
                                                         disconnected = NO;
                                                         return YES;
                                                       }));

        ASSERT_TRUE(window.Apply(0, Capture{true}));
        ASSERT_TRUE(window.Apply(0, RelativeMouse{true}));
        EXPECT_TRUE(disconnected == YES);
        failures = 1;
        NSEvent* const escape = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                                 location:NSZeroPoint
                                            modifierFlags:0
                                                timestamp:NSProcessInfo.processInfo.systemUptime
                                             windowNumber:handle.windowNumber
                                                  context:nil
                                               characters:@"\x1b"
                              charactersIgnoringModifiers:@"\x1b"
                                                isARepeat:NO
                                                  keyCode:kVK_Escape];
        [NSApp postEvent:escape atStart:NO];
        ASSERT_TRUE(window.Pump());
        EXPECT_EQ(attempts, 1);
        EXPECT_TRUE(window.Current().Captured);
        EXPECT_TRUE(window.Current().Relative);
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 0);
        ASSERT_TRUE(WaitUntil(window, [&] { return !window.Current().Relative; }));
        EXPECT_EQ(attempts, 2);
        EXPECT_FALSE(window.Current().Captured);
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 1);
        EXPECT_TRUE(disconnected == NO);

        ASSERT_TRUE(window.Apply(0, Capture{true}));
        ASSERT_TRUE(window.Apply(0, RelativeMouse{true}));
        failures = 1;
        ASSERT_TRUE(window.Apply(0, RelativeMouse{false}));
        EXPECT_TRUE(window.Current().Relative);
        ASSERT_TRUE(WaitUntil(window, [&] { return !window.Current().Relative; }));
        EXPECT_EQ(attempts, 4);
        EXPECT_TRUE(disconnected == NO);
        EXPECT_TRUE(window.Current().Captured);
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 1);

        ASSERT_TRUE(window.Apply(0, RelativeMouse{true}));
        failures = 1;
        ASSERT_TRUE(window.Apply(40, RelativeMouse{false}));
        ASSERT_TRUE(sink.FindConfirmation(40));
        EXPECT_EQ(sink.FindConfirmation(40)->Outcome, Outcome::kFailed);
        EXPECT_TRUE(sink.FindConfirmation(40)->Actual.Relative);
        ASSERT_TRUE(window.Pump());
        EXPECT_EQ(attempts, 5);
        EXPECT_TRUE(window.Current().Relative);
        EXPECT_TRUE(disconnected == YES);
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 1);

        failures = 2;
        EXPECT_TRUE(window.Close());
        EXPECT_EQ(attempts, 8);
        EXPECT_TRUE(disconnected == NO);
        EXPECT_EQ(detail::BorrowNative(window).View, nullptr);
        EXPECT_EQ(window.Current().Id, 0U);
        EXPECT_EQ(sink.Count(EventKind::kCaptureLost), 1);

        ASSERT_TRUE(window.Open({}, Role::kGame, sink));
        ASSERT_TRUE(WaitUntil(window, [&] { return window.Current().Focused; }));
        ASSERT_TRUE(window.Apply(0, RelativeMouse{true}));
        failures = detail::kClosePointerAttempts + 1;
        const auto closed = window.Close();
        ASSERT_FALSE(closed);
        EXPECT_EQ(closed.error(), detail::Fail(detail::Failure::kPointerRecovery).error());
        EXPECT_EQ(attempts, 8 + detail::kClosePointerAttempts);
        EXPECT_EQ(detail::BorrowNative(window).View, nullptr);
        EXPECT_EQ(window.Current().Id, 0U);
        EXPECT_TRUE(disconnected == YES);

        // 所有 Pangu 窗口均已关闭，只运行 AppKit 主循环等待恢复。
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (disconnected == YES && std::chrono::steady_clock::now() < deadline)
        {
            [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
        }
        ASSERT_TRUE(disconnected == NO);
        EXPECT_EQ(attempts, 8 + detail::kClosePointerAttempts + 2);

        ASSERT_TRUE(window.Open({}, Role::kGame, sink));
        ASSERT_TRUE(WaitUntil(window, [&] { return window.Current().Focused; }));
        ASSERT_TRUE(window.Apply(0, RelativeMouse{true}));
        failures = (detail::kClosePointerAttempts * 2) + 1;
        const int beforeFinalClose = attempts;
        EXPECT_FALSE(window.Close());
        EXPECT_FALSE(window.Close());
        EXPECT_TRUE(disconnected == YES);
        EXPECT_EQ(attempts, beforeFinalClose + (detail::kClosePointerAttempts * 2));
        EXPECT_TRUE(window.Close());
        EXPECT_TRUE(disconnected == NO);
        EXPECT_EQ(attempts, beforeFinalClose + (detail::kClosePointerAttempts * 2) + 2);
    }
}

TEST(MacNative, InitialFullscreenFailurePreservesWindow)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        auto* const toggle = class_getInstanceMethod(NSWindow.class, @selector(toggleFullScreen:));
        ASSERT_NE(toggle, nullptr);
        __block NSWindow* attempted{};
        const IMP intercept = imp_implementationWithBlock(^(NSWindow* handle, id sender) {
          static_cast<void>(sender);
          attempted = handle;
        });
        ASSERT_NE(intercept, nullptr);
        const IMP original = method_setImplementation(toggle, intercept);
        const Settings settings{.Content = {.Width = 640, .Height = 360}, .Display = Mode::kBorderless};
        const auto opened = window.Open(settings, Role::kGame, sink);
        method_setImplementation(toggle, original);
        EXPECT_TRUE(imp_removeBlock(intercept));

        ASSERT_TRUE(opened);
        ASSERT_NE(attempted, nil);
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        ASSERT_EQ(attempted, view.window);
        const auto generation = window.Current().Id;
        [attempted.delegate windowDidFailToEnterFullScreen:attempted];

        ASSERT_TRUE(window.Pump());
        EXPECT_EQ(window.Current().Display, Mode::kWindowed);
        EXPECT_EQ(window.Current().Id, generation);
        EXPECT_EQ(window.Current().Content, settings.Content);
        EXPECT_EQ(sink.Count(EventKind::kConfirmation), 0);
        EXPECT_EQ(sink.Count(EventKind::kSurfaceInvalidated), 0);
        EXPECT_TRUE(window.Apply(0, Extent{.Width = 680, .Height = 400}));
    }
}

TEST(MacNative, MinimizeAndRestorePublishLifecycle)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        ASSERT_TRUE(window.Open({}, Role::kGame, sink));
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        NSWindow* const handle = view.window;
        ASSERT_NE(handle, nil);
        const auto visible = window.Current();
        ASSERT_NE(visible.Framebuffer, Extent{});

        [handle miniaturize:nil];
        ASSERT_TRUE(WaitUntil(window, [&] { return sink.Count(EventKind::kMinimized) == 1; }));
        EXPECT_TRUE(window.Current().Minimized);
        EXPECT_EQ(window.Current().Content, visible.Content);
        EXPECT_EQ(window.Current().Framebuffer, Extent{});
        EXPECT_EQ(window.Current().Id, visible.Id);

        [handle deminiaturize:nil];
        ASSERT_TRUE(WaitUntil(window, [&] { return sink.Count(EventKind::kRestored) == 1; }));
        EXPECT_FALSE(window.Current().Minimized);
        EXPECT_EQ(window.Current().Content, visible.Content);
        EXPECT_EQ(window.Current().Framebuffer, visible.Framebuffer);
        EXPECT_EQ(window.Current().Id, visible.Id);
        EXPECT_EQ(sink.Count(EventKind::kSurfaceInvalidated), 0);
    }
}

TEST(MacNative, CancelingNativeDialogPreservesWindow)
{
    @autoreleasepool
    {
        RecordingSink sink;
        Window window;
        ASSERT_TRUE(window.Open({}, Role::kEditor, sink));
        auto* const view = (__bridge NSView*)detail::BorrowNative(window).View;
        NSWindow* const handle = view.window;
        ASSERT_NE(handle, nil);
        const auto generation = window.Current().Id;

        [handle performClose:nil];
        ASSERT_EQ(sink.Count(EventKind::kCloseRequested), 1);
        EXPECT_EQ(sink.Count(EventKind::kSurfaceInvalidated), 0);
        constexpr unsigned short kWKey = 13;
        constexpr unsigned short kQKey = 12;
        ASSERT_TRUE(SendCommandKey(handle, @"w", kWKey));
        ASSERT_TRUE(WaitUntil(window, [&] { return sink.Count(EventKind::kCloseRequested) == 2; }));

        Window* const surface = &window;
        id<NSApplicationDelegate> const appDelegate = NSApp.delegate;
        NSTimer* const cancel =
            [NSTimer timerWithTimeInterval:0.05
                                   repeats:NO
                                     block:^(NSTimer*) {
                                       EXPECT_EQ([appDelegate applicationShouldTerminate:NSApp], NSTerminateCancel);
                                       EXPECT_FALSE([handle.delegate windowShouldClose:handle]);
                                       EXPECT_FALSE(surface->Pump());
                                       EXPECT_FALSE(surface->Close());
                                       [NSApp stopModalWithCode:NSAlertThirdButtonReturn];
                                     }];
        [NSRunLoop.mainRunLoop addTimer:cancel forMode:NSModalPanelRunLoopMode];
        const auto choice = window.ConfirmUnsaved("Save before closing?");
        [cancel invalidate];
        ASSERT_TRUE(choice);
        EXPECT_EQ(*choice, DialogChoice::kCancel);
        EXPECT_EQ(sink.Count(EventKind::kCloseRequested), 2);
        EXPECT_EQ(window.Current().Id, generation);
        EXPECT_EQ(detail::BorrowNative(window).View, (__bridge void*)view);

        ASSERT_TRUE(SendCommandKey(handle, @"q", kQKey));
        ASSERT_TRUE(WaitUntil(window, [&] { return sink.Count(EventKind::kCloseRequested) == 3; }));
        EXPECT_TRUE(window.Close());
        EXPECT_EQ(sink.Count(EventKind::kSurfaceInvalidated), 1);
    }
}
} // namespace
} // namespace pg::window
