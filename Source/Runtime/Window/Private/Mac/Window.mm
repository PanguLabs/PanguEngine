#include "WindowState.h"

#import <QuartzCore/CATransaction.h>

#include <exception>
@interface PanguMacWindowDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
- (instancetype)initWithState:(pg::window::detail::WindowState*)state;
- (void)detach;
- (void)refreshForWindow:(NSNotification*)notification;
- (void)refreshForApplication:(NSNotification*)notification;
- (void)viewFrameChanged:(NSNotification*)notification;
- (void)requestClose:(id)sender;
@end

@implementation PanguMacWindowDelegate
{
    pg::window::detail::WindowState* State;
}

- (instancetype)initWithState:(pg::window::detail::WindowState*)state
{
    self = [super init];
    if (self != nil)
    {
        State = state;
    }
    return self;
}

- (void)detach
{
    State = nullptr;
}

- (BOOL)windowShouldClose:(NSWindow*)sender
{
    if (State != nullptr && State->Handle == sender)
    {
        State->RequestClose();
    }
    return NO;
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
    if (State != nullptr && sender == NSApp)
    {
        State->RequestClose();
    }
    return NSTerminateCancel;
}

- (void)requestClose:(id)sender
{
    static_cast<void>(sender);
    if (State != nullptr)
    {
        State->RequestClose();
    }
}

- (void)windowWillEnterFullScreen:(NSNotification*)notification
{
    if (State != nullptr && State->Handle == notification.object)
    {
        State->NativeModeWillChange(pg::window::Mode::kBorderless);
    }
}

- (void)windowWillExitFullScreen:(NSNotification*)notification
{
    if (State != nullptr && State->Handle == notification.object)
    {
        State->NativeModeWillChange(pg::window::Mode::kWindowed);
    }
}

- (void)windowDidEnterFullScreen:(NSNotification*)notification
{
    if (State != nullptr && State->Handle == notification.object)
    {
        State->NativeModeDidChange(pg::window::Mode::kBorderless, true);
    }
}

- (void)windowDidExitFullScreen:(NSNotification*)notification
{
    if (State != nullptr && State->Handle == notification.object)
    {
        State->NativeModeDidChange(pg::window::Mode::kWindowed, true);
    }
}

- (void)windowDidFailToEnterFullScreen:(NSWindow*)sender
{
    if (State != nullptr && State->Handle == sender)
    {
        State->NativeModeDidChange(pg::window::Mode::kBorderless, false);
    }
}

- (void)windowDidFailToExitFullScreen:(NSWindow*)sender
{
    if (State != nullptr && State->Handle == sender)
    {
        State->NativeModeDidChange(pg::window::Mode::kWindowed, false);
    }
}

- (void)windowDidBecomeKey:(NSNotification*)notification
{
    [self refreshForWindow:notification];
}

- (void)windowDidResignKey:(NSNotification*)notification
{
    [self refreshForWindow:notification];
}

- (void)applicationWillResignActive:(NSNotification*)notification
{
    if (State != nullptr && NSApp == notification.object)
    {
        State->ResetTextInput();
        State->RequestPointerRelease();
    }
}

- (void)applicationDidResignActive:(NSNotification*)notification
{
    [self refreshForApplication:notification];
}

- (void)applicationDidBecomeActive:(NSNotification*)notification
{
    [self refreshForApplication:notification];
}

- (void)windowDidMiniaturize:(NSNotification*)notification
{
    [self refreshForWindow:notification];
}

- (void)windowDidDeminiaturize:(NSNotification*)notification
{
    [self refreshForWindow:notification];
}

- (void)windowDidChangeBackingProperties:(NSNotification*)notification
{
    [self refreshForWindow:notification];
}

- (void)windowDidMove:(NSNotification*)notification
{
    if (State != nullptr && State->Handle == notification.object)
    {
        [State->TextContext invalidateCharacterCoordinates];
    }
}

- (void)refreshForWindow:(NSNotification*)notification
{
    if (State != nullptr && State->Handle == notification.object)
    {
        State->Record(State->Refresh());
    }
}

- (void)refreshForApplication:(NSNotification*)notification
{
    if (State != nullptr && NSApp == notification.object)
    {
        State->Record(State->Refresh());
    }
}

- (void)viewFrameChanged:(NSNotification*)notification
{
    if (State != nullptr && State->View == notification.object)
    {
        State->Record(State->Refresh());
    }
}
@end

namespace pg::window::detail
{
namespace
{
// AppKit 只允许在主线程操作。应用事件队列在进程内共用。
WindowState*& ActiveWindow() noexcept
{
    static WindowState* active{};
    return active;
}

std::uint64_t NextWindowId() noexcept
{
    static std::uint64_t nextId{1};
    return nextId++;
}

NSMenu* MakeMainMenu(NSApplication* application, PanguMacWindowDelegate* delegate)
{
    NSMenu* const menu = [NSMenu new];
    NSMenuItem* const appItem = [NSMenuItem new];
    appItem.submenu = [NSMenu new];
    [menu addItem:appItem];
    NSMenuItem* const quit = [appItem.submenu addItemWithTitle:NSLocalizedString(@"Quit", @"退出应用菜单项")
                                                        action:@selector(terminate:)
                                                 keyEquivalent:@"q"];
    quit.target = application;
    NSMenuItem* const fileItem = [NSMenuItem new];
    fileItem.title = NSLocalizedString(@"File", @"文件菜单");
    fileItem.submenu = [[NSMenu alloc] initWithTitle:fileItem.title];
    [menu addItem:fileItem];
    NSMenuItem* const close = [fileItem.submenu addItemWithTitle:NSLocalizedString(@"Close Window", @"关闭窗口菜单项")
                                                          action:@selector(requestClose:)
                                                   keyEquivalent:@"w"];
    close.target = delegate;
    return menu;
}
} // namespace

bool WindowState::IsOwner() const noexcept { return MainThreadOwner && NSThread.isMainThread == YES; }

Status WindowState::CheckIdle() const noexcept
{
    if (!IsOwner())
    {
        return Fail(Failure::kWrongThread);
    }
    return InCallback || InNativeOperation || InModalDialog ? Fail(Failure::kBusy) : Status{};
}

Status WindowState::CheckOpen() const noexcept
{
    if (const auto idle = CheckIdle(); !idle)
    {
        return idle;
    }
    return Actual.Id == 0 ? Fail(Failure::kClosed) : Status{};
}

Status WindowState::Refresh()
{
    const NSRect bounds = View.bounds;
    const NSRect backing = [View convertRectToBacking:bounds];
    const auto content = BackingSize(bounds.size.width, bounds.size.height);
    const auto pixels = BackingSize(backing.size.width, backing.size.height);
    if (!content || !pixels)
    {
        return Fail(Failure::kSizeOverflow);
    }
    const CGFloat scale = Handle.backingScaleFactor;
    if (NSEqualRects(Layer.frame, bounds) == NO || Layer.contentsScale != scale)
    {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        Layer.frame = bounds;
        Layer.contentsScale = scale;
        [CATransaction commit];
    }
    const auto previous = Actual;
    Actual.Content = *content;
    Actual.Minimized = Handle.miniaturized == YES;
    Actual.Framebuffer = Handle.visible == YES && !Actual.Minimized ? *pixels : Extent{};
    Actual.Scale = static_cast<float>(scale);
    Actual.Focused = Handle.keyWindow == YES && NSApp.active == YES;
    if (Actual.Focused && (!previous.Focused || (previous.Minimized && !Actual.Minimized)))
    {
        InputFocusSince = NSProcessInfo.processInfo.systemUptime;
    }
    const bool scaleChanged = previous.Scale != Actual.Scale;
    const bool resized = previous.Content != Actual.Content || previous.Framebuffer != Actual.Framebuffer;
    if (scaleChanged || resized)
    {
        [TextContext invalidateCharacterCoordinates];
    }
    if (scaleChanged)
    {
        Notify(EventKind::kDpiChanged);
    }
    if (previous.Minimized != Actual.Minimized)
    {
        Notify(Actual.Minimized ? EventKind::kMinimized : EventKind::kRestored);
    }
    if (resized)
    {
        Notify(EventKind::kResized);
    }
    if (previous.Focused != Actual.Focused)
    {
        Notify(Actual.Focused ? EventKind::kFocusGained : EventKind::kFocusLost);
    }
    if ((!Actual.Focused && previous.Focused) || (Actual.Minimized && !previous.Minimized))
    {
        ResetTextInput();
        Drag.Reset();
        RequestPointerRelease();
    }
    UpdateCursor();
    return {};
}

void WindowState::Release()
{
    ResetTextInput();
    [Delegate detach];
    if (Delegate != nil)
    {
        [NSNotificationCenter.defaultCenter removeObserver:Delegate];
        Handle.delegate = nil;
        if (NSApp.delegate == Delegate)
        {
            NSApp.delegate = PreviousDelegate;
        }
    }
    if (Menu != nil && NSApp.mainMenu == Menu)
    {
        NSApp.mainMenu = PreviousMenu;
    }
    NSWindow* const handle = Handle;
    DetachContentView();
    Handle = nil;
    View = nil;
    Layer = nil;
    Delegate = nil;
    PreviousDelegate = nil;
    PreviousMenu = nil;
    Menu = nil;
    [handle close];
    if (Actual.Id != 0)
    {
        Actual.Framebuffer = {};
        Notify(EventKind::kSurfaceInvalidated);
    }
    Sink = nullptr;
    NativeSink = nullptr;
    Actual = {};
    PendingMode.reset();
    WindowedContent.reset();
    Resizable = false;
    Drag.Reset();
    PendingPointer = {};
    Cursor = nil;
    InputFocusSince = {};
    if (ActiveWindow() == this)
    {
        ActiveWindow() = nullptr;
    }
}

Status WindowState::Create(const Settings& settings)
{
    NSString* const title = ToNSString(settings.Title);
    if (title == nil)
    {
        return Fail(Failure::kInvalidArgument);
    }
    NSApplication* const application = NSApplication.sharedApplication;
    if (application == nil)
    {
        return Fail(Failure::kNative);
    }
    if (application.activationPolicy != NSApplicationActivationPolicyRegular &&
        [application setActivationPolicy:NSApplicationActivationPolicyRegular] == NO)
    {
        return Fail(Failure::kNative);
    }
    static bool launched{};
    if (!launched)
    {
        if (application.running == NO)
        {
            [application finishLaunching];
        }
        launched = true;
    }
    auto style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    if (settings.Resizable)
    {
        style |= NSWindowStyleMaskResizable;
    }
    Handle = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, settings.Content.Width, settings.Content.Height)
                                         styleMask:style
                                           backing:NSBackingStoreBuffered
                                             defer:NO];
    if (Handle == nil)
    {
        return Fail(Failure::kNative);
    }
    Handle.releasedWhenClosed = NO;
    Handle.collectionBehavior =
        NSWindowCollectionBehaviorFullScreenPrimary | NSWindowCollectionBehaviorFullScreenDisallowsTiling;
    Resizable = settings.Resizable;
    View = MakeContentView(Handle.contentView.bounds);
    Layer = [CAMetalLayer layer];
    Delegate = [[PanguMacWindowDelegate alloc] initWithState:this];
    Menu = MakeMainMenu(application, Delegate);
    if (View == nil || Layer == nil || Delegate == nil || Menu == nil)
    {
        return Fail(Failure::kNative);
    }
    Handle.title = title;
    View.layer = Layer;
    View.wantsLayer = YES;
    Handle.contentView = View;
    Handle.acceptsMouseMovedEvents = YES;
    if ([Handle makeFirstResponder:View] == NO)
    {
        return Fail(Failure::kNative);
    }
    PreviousDelegate = application.delegate;
    PreviousMenu = application.mainMenu;
    application.delegate = Delegate;
    application.mainMenu = Menu;
    Handle.delegate = Delegate;
    View.postsFrameChangedNotifications = YES;
    [NSNotificationCenter.defaultCenter addObserver:Delegate
                                           selector:@selector(viewFrameChanged:)
                                               name:NSViewFrameDidChangeNotification
                                             object:View];
    [Handle center];
    [Handle makeKeyAndOrderFront:nil];
    [application activate];
    Record(Refresh());
    return TakeResult();
}
} // namespace pg::window::detail

namespace pg::window
{
using detail::Fail;
using detail::Failure;

Window::Window()
    : State(std::make_unique<detail::WindowState>())
{
}

Window::~Window()
{
    if (State->Handle != nil)
    {
        [[maybe_unused]] const auto closed = Close();
        if (State->Handle != nil)
        {
            std::terminate();
        }
    }
}

Status Window::Open(const Settings& settings, Role /*role*/, EventSink& sink)
{
    @autoreleasepool
    {
        if (const auto idle = State->CheckIdle(); !idle)
        {
            return idle;
        }
        if (detail::ActiveWindow() != nullptr)
        {
            return Fail(Failure::kBusy);
        }
        if (!detail::IsValidContentExtent(settings.Content) ||
            (settings.Display != Mode::kWindowed && settings.Display != Mode::kBorderless))
        {
            return Fail(Failure::kInvalidArgument);
        }
        State->InNativeOperation = true;
        detail::ActiveWindow() = State.get();
        if (const auto result = State->Create(settings); !result)
        {
            State->Release();
            State->InNativeOperation = false;
            return result;
        }
        State->Actual.Id = detail::NextWindowId();
        if (settings.Display == Mode::kBorderless)
        {
            State->ApplyInitialFullscreen();
        }
        State->Sink = &sink;
        State->NativeSink = dynamic_cast<detail::NativeEventSink*>(&sink);
        State->InNativeOperation = false;
        return {};
    }
}

Metrics Window::Current() const noexcept { return State->IsOwner() ? State->Actual : Metrics{}; }

Capabilities Window::Supported() const noexcept
{
    if (!State->IsOwner() || State->Actual.Id == 0)
    {
        return {};
    }
    return {
        .Title = true,
        .Size = State->Resizable,
        .Display = true,
        .Capture = true,
        .Relative = true,
        .Cursor = true,
    };
}

detail::NativeView detail::BorrowNative(const Window& window) noexcept
{
    const auto& state = *window.State;
    if (!state.IsOwner() || state.Actual.Id == 0)
    {
        return {};
    }
    return {.View = (__bridge void*)state.View, .Layer = (__bridge void*)state.Layer};
}

Status Window::Close()
{
    @autoreleasepool
    {
        if (const auto idle = State->CheckIdle(); !idle)
        {
            return idle;
        }
        State->InNativeOperation = true;
        State->Record(State->ClosePointer());
        State->Release();
        State->InNativeOperation = false;
        return State->TakeResult();
    }
}

} // namespace pg::window
