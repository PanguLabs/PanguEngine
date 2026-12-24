#pragma once

#include "MacWindowPixel.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ImageIO/ImageIO.h>
#import <Metal/Metal.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

namespace pg::test::mac
{
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

struct ReleaseCF
{
    void operator()(CFTypeRef value) const noexcept { CFRelease(value); }
};

template <class Ref>
using CFHandle = std::unique_ptr<std::remove_pointer_t<Ref>, ReleaseCF>;

inline int Fail(std::string_view reason)
{
    std::println(stderr, "AppKit observation failed: {}", reason);
    return EXIT_FAILURE;
}

// 只诊断前置条件，权限由运行实窗验收的登录用户提供。
inline bool Preflight()
{
    bool ready = true;
    const auto require = [&ready](bool available, std::string_view condition)
    {
        if (!available)
        {
            std::println(stderr, "Missing AppKit precondition: {}", condition);
            ready = false;
        }
    };
    struct stat console{};
    require(stat("/dev/console", &console) == 0 && console.st_uid == getuid() && console.st_uid != 0 &&
                NSWorkspace.sharedWorkspace.frontmostApplication != nil,
            "active graphical login for the current user");
    require(AXIsProcessTrusted() != 0U, "Accessibility permission");
    require(CGPreflightScreenCaptureAccess(), "Screen Recording permission");
    require(MTLCreateSystemDefaultDevice() != nil, "Metal device");
    if (@available(macOS 14.0, *))
    {
        return ready;
    }
    require(false, "macOS 14 or later for ScreenCaptureKit");
    return false;
}

inline bool WaitUntil(Clock::time_point deadline, const auto& predicate)
{
    while (Clock::now() < deadline)
    {
        @autoreleasepool
        {
            if (predicate())
            {
                return true;
            }
            const auto next = Clock::now() + 25ms;
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.025]];
            // 没有注册事件源时 NSRunLoop 可能立即返回。
            std::this_thread::sleep_until(next);
        }
    }
    return false;
}

inline bool FreshDirectory(NSString* path)
{
    return [NSFileManager.defaultManager createDirectoryAtPath:path
                                   withIntermediateDirectories:NO
                                                    attributes:nil
                                                         error:nil] == YES;
}

class Child final
{
public:
    Child() = default;
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    Child(Child&&) = delete;
    Child& operator=(Child&&) = delete;

    ~Child()
    {
        if (Running())
        {
            static_cast<void>(kill(Process, SIGTERM));
            if (!WaitUntil(Clock::now() + 2s, [this] { return !Running(); }) && Running())
            {
                // waitpid 未回收时，系统不会把本轮子进程的 PID 分配给其他进程。
                static_cast<void>(kill(Process, SIGKILL));
                while (waitpid(Process, &Status, 0) == -1 && errno == EINTR)
                {
                }
            }
        }
    }

    bool Start(NSString* executable, NSArray<NSString*>* arguments, NSString* directory,
               NSDictionary<NSString*, NSString*>* environment)
    {
        if (Process != 0)
        {
            return false;
        }
        Log = [directory stringByAppendingPathComponent:@"process.log"];
        posix_spawn_file_actions_t actions{};
        if (posix_spawn_file_actions_init(&actions) != 0)
        {
            return false;
        }
        const bool configured =
            posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) == 0 &&
            posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, Log.fileSystemRepresentation,
                                             O_WRONLY | O_CREAT | O_EXCL, 0600) == 0 &&
            posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) == 0 &&
            posix_spawn_file_actions_addchdir_np(&actions, directory.fileSystemRepresentation) == 0;
        const auto spawn = [&]
        {
            std::vector<std::string> entries;
            entries.reserve(environment.count);
            for (NSString* name in environment)
            {
                entries.emplace_back([NSString stringWithFormat:@"%@=%@", name, environment[name]].UTF8String);
            }
            std::vector<std::string> parameters{executable.fileSystemRepresentation};
            for (NSString* argument in arguments)
            {
                parameters.emplace_back(argument.UTF8String);
            }
            std::vector<char*> argv;
            std::vector<char*> envp;
            argv.reserve(parameters.size() + 1);
            envp.reserve(entries.size() + 1);
            for (auto& argument : parameters)
            {
                argv.push_back(argument.data());
            }
            for (auto& entry : entries)
            {
                envp.push_back(entry.data());
            }
            argv.push_back(nullptr);
            envp.push_back(nullptr);
            pid_t started = 0;
            const int result =
                posix_spawn(&started, executable.fileSystemRepresentation, &actions, nullptr, argv.data(), envp.data());
            if (result != 0)
            {
                std::println(stderr, "Could not start {}: posix_spawn error {}", executable.UTF8String, result);
                return false;
            }
            Process = started;
            return true;
        };
        const bool spawned = configured && spawn();
        static_cast<void>(posix_spawn_file_actions_destroy(&actions));
        return spawned;
    }

    [[nodiscard]] bool Running() const
    {
        if (Process == 0 || Reaped)
        {
            return false;
        }
        pid_t result = waitpid(Process, &Status, WNOHANG);
        while (result == -1 && errno == EINTR)
        {
            result = waitpid(Process, &Status, WNOHANG);
        }
        Reaped = result != 0;
        Normal = result == Process && WIFEXITED(Status) && WEXITSTATUS(Status) == EXIT_SUCCESS;
        return !Reaped;
    }

    [[nodiscard]] pid_t Pid() const { return Process; }
    [[nodiscard]] bool ExitedNormally() const { return !Running() && Normal; }
    [[nodiscard]] NSString* ReadLog() const
    {
        return [NSString stringWithContentsOfFile:Log encoding:NSUTF8StringEncoding error:nil];
    }

private:
    pid_t Process{};
    mutable int Status{};
    mutable bool Reaped{};
    mutable bool Normal{};
    NSString* Log = nil;
};

struct Window
{
    pid_t Pid{};
    CGWindowID Id{};
    CGRect Bounds{};
};

enum class Rejection : std::uint8_t
{
    kNone,
    kPermission,
    kExited,
    kOwnership,
    kFocus,
    kStale,
    kTimeout,
};

[[nodiscard]] inline Rejection Confirm(bool permitted, bool running, pid_t child, const Window& expected,
                                       const Window& current, pid_t foreground, bool focused)
{
    if (!permitted)
    {
        return Rejection::kPermission;
    }
    if (!running)
    {
        return Rejection::kExited;
    }
    if (child <= 0 || expected.Pid != child || current.Pid != child || expected.Id == 0 || current.Id != expected.Id)
    {
        return Rejection::kOwnership;
    }
    if (foreground != child || !focused)
    {
        return Rejection::kFocus;
    }
    return Rejection::kNone;
}

[[nodiscard]] inline Rejection ConfirmCapture(unsigned request, unsigned completed, Clock::time_point deadline,
                                              bool uninterrupted = true)
{
    if (Clock::now() >= deadline)
    {
        return Rejection::kTimeout;
    }
    if (!uninterrupted)
    {
        return Rejection::kFocus;
    }
    return request != 0U && request == completed ? Rejection::kNone : Rejection::kStale;
}

[[nodiscard]] inline Window MatchWindow(NSArray<NSDictionary*>* windows, pid_t pid, NSString* title, CGWindowID id)
{
    Window result;
    for (NSDictionary* info in windows)
    {
        const CGWindowID number = [info[(__bridge NSString*)kCGWindowNumber] unsignedIntValue];
        if (number == 0 || [info[(__bridge NSString*)kCGWindowOwnerPID] intValue] != pid ||
            [info[(__bridge NSString*)kCGWindowLayer] intValue] != 0 ||
            [info[(__bridge NSString*)kCGWindowName] isEqualToString:title] == NO)
        {
            continue;
        }
        CGRect bounds{};
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)info[(__bridge NSString*)kCGWindowBounds],
                                                    &bounds) ||
            CGRectIsEmpty(bounds) || result.Id != 0)
        {
            return {};
        }
        result = {.Pid = pid, .Id = number, .Bounds = bounds};
    }
    // AX 不公开 CGWindowID。即使已有目标 ID，出现第二个同名原生窗口时也不能辨别焦点对象。
    return id == 0 || result.Id == id ? result : Window{};
}

[[nodiscard]] inline Window FindWindow(pid_t pid, NSString* title, CGWindowID id = kCGNullWindowID)
{
    NSArray<NSDictionary*>* const windows =
        CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    return MatchWindow(windows, pid, title, id);
}

[[nodiscard]] inline CFHandle<CFTypeRef> Attribute(AXUIElementRef element, CFStringRef name)
{
    CFTypeRef value = nullptr;
    if (element != nullptr && AXUIElementCopyAttributeValue(element, name, &value) == kAXErrorSuccess)
    {
        return CFHandle<CFTypeRef>{value};
    }
    return {};
}

[[nodiscard]] inline CFHandle<AXUIElementRef> FocusedWindow(const Window& window, NSString* title)
{
    const CFHandle<AXUIElementRef> application{AXUIElementCreateApplication(window.Pid)};
    if (!application || AXUIElementSetMessagingTimeout(application.get(), 0.5F) != kAXErrorSuccess)
    {
        return {};
    }
    auto focused = Attribute(application.get(), kAXFocusedWindowAttribute);
    if (!focused || CFGetTypeID(focused.get()) != AXUIElementGetTypeID())
    {
        return {};
    }
    const auto* const element = static_cast<AXUIElementRef>(focused.get());
    const auto windows = Attribute(application.get(), kAXWindowsAttribute);
    if (!windows || CFGetTypeID(windows.get()) != CFArrayGetTypeID())
    {
        return {};
    }
    CFIndex matches = 0;
    bool foundFocus = false;
    const auto* const candidates = static_cast<CFArrayRef>(windows.get());
    for (CFIndex index = 0; index < CFArrayGetCount(candidates); ++index)
    {
        const auto* const candidate = static_cast<AXUIElementRef>(CFArrayGetValueAtIndex(candidates, index));
        if (candidate != nullptr && CFGetTypeID(candidate) == AXUIElementGetTypeID())
        {
            const auto candidateTitle = Attribute(candidate, kAXTitleAttribute);
            if (candidateTitle && CFEqual(candidateTitle.get(), (__bridge CFStringRef)title) != 0U)
            {
                ++matches;
                foundFocus = foundFocus || CFEqual(candidate, element) != 0U;
            }
        }
    }
    if (matches != 1 || !foundFocus)
    {
        return {};
    }
    const auto nativeTitle = Attribute(element, kAXTitleAttribute);
    const auto position = Attribute(element, kAXPositionAttribute);
    const auto size = Attribute(element, kAXSizeAttribute);
    CGPoint origin{};
    CGSize extent{};
    pid_t owner = 0;
    if (AXUIElementGetPid(element, &owner) != kAXErrorSuccess || owner != window.Pid || !nativeTitle ||
        CFEqual(nativeTitle.get(), (__bridge CFStringRef)title) == 0U || !position || !size ||
        CFGetTypeID(position.get()) != AXValueGetTypeID() || CFGetTypeID(size.get()) != AXValueGetTypeID() ||
        AXValueGetValue(static_cast<AXValueRef>(position.get()), kAXValueTypeCGPoint, &origin) == 0U ||
        AXValueGetValue(static_cast<AXValueRef>(size.get()), kAXValueTypeCGSize, &extent) == 0U ||
        !CGRectEqualToRect(CGRect{.origin = origin, .size = extent}, window.Bounds))
    {
        return {};
    }
    return CFHandle<AXUIElementRef>{static_cast<AXUIElementRef>(focused.release())};
}

[[nodiscard]] inline CFHandle<AXUIElementRef> RequireForeground(const Child& child, const Window& window,
                                                                NSString* title)
{
    if (!child.Running() || AXIsProcessTrusted() == 0U || !CGPreflightScreenCaptureAccess())
    {
        return {};
    }
    const auto current = FindWindow(child.Pid(), title, window.Id);
    const auto foreground = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    if (Confirm(true, child.Running(), child.Pid(), window, current, foreground, true) != Rejection::kNone)
    {
        return {};
    }
    return FocusedWindow(current, title);
}

class CaptureFocus final
{
public:
    explicit CaptureFocus(pid_t pid, AXUIElementRef window = nullptr)
    {
        AXObserverRef observer = nullptr;
        const auto changed = [](AXObserverRef, AXUIElementRef, CFStringRef, void* context)
        { static_cast<std::atomic_bool*>(context)->store(false); };
        if (AXObserverCreate(pid, changed, &observer) != kAXErrorSuccess)
        {
            return;
        }
        Observer.reset(observer);
        const CFHandle<AXUIElementRef> app{AXUIElementCreateApplication(pid)};
        const auto watch = [this, observer](AXUIElementRef target, CFStringRef notification)
        { return AXObserverAddNotification(observer, target, notification, Active.get()) == kAXErrorSuccess; };
        if (!app || !watch(app.get(), kAXFocusedWindowChangedNotification) ||
            !watch(app.get(), kAXApplicationDeactivatedNotification) ||
            (window != nullptr && (!watch(window, kAXMovedNotification) || !watch(window, kAXResizedNotification) ||
                                   !watch(window, kAXUIElementDestroyedNotification))))
        {
            Observer.reset();
            return;
        }
        CFRunLoopAddSource(CFRunLoopGetCurrent(), AXObserverGetRunLoopSource(observer), kCFRunLoopDefaultMode);
        const auto active = Active;
        WorkspaceToken = [NSWorkspace.sharedWorkspace.notificationCenter
            addObserverForName:NSWorkspaceDidActivateApplicationNotification
                        object:nil
                         queue:nil
                    usingBlock:^(NSNotification* notification) {
                      NSRunningApplication* const application = notification.userInfo[NSWorkspaceApplicationKey];
                      if (application.processIdentifier != pid)
                      {
                          active->store(false);
                      }
                    }];
    }

    ~CaptureFocus()
    {
        if (WorkspaceToken != nil)
        {
            [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:WorkspaceToken];
        }
        if (Observer)
        {
            CFRunLoopRemoveSource(CFRunLoopGetCurrent(), AXObserverGetRunLoopSource(Observer.get()),
                                  kCFRunLoopDefaultMode);
        }
    }

    CaptureFocus(const CaptureFocus&) = delete;
    CaptureFocus& operator=(const CaptureFocus&) = delete;
    CaptureFocus(CaptureFocus&&) = delete;
    CaptureFocus& operator=(CaptureFocus&&) = delete;

    [[nodiscard]] bool Unchanged() const { return WorkspaceToken != nil && Active->load(); }

private:
    std::shared_ptr<std::atomic_bool> Active = std::make_shared<std::atomic_bool>(true);
    CFHandle<AXObserverRef> Observer;
    id WorkspaceToken = nil;
};

struct Frame
{
    CFHandle<CGImageRef> Image;
    std::unique_ptr<CaptureFocus> Focus;
    Window Captured;
    CGFloat Scale{};
    CGRect Region{};
};

class Observer final
{
public:
    explicit Observer(const Child& child)
        : Product(child)
    {
    }

    [[nodiscard]] bool Bind(NSString* title)
    {
        return WaitUntil(Clock::now() + 15s,
                         [&]
                         {
                             const auto window = FindWindow(Product.Pid(), title, Target.Id);
                             if (!RequireForeground(Product, window, title))
                             {
                                 return !Product.Running();
                             }
                             Target = window;
                             return true;
                         }) &&
               Product.Running() && Target.Id != 0 && RequireForeground(Product, Target, title) != nullptr;
    }

    [[nodiscard]] const Window& TargetWindow() const { return Target; }

    [[nodiscard]] Frame Capture(NSString* title) API_AVAILABLE(macos(14.0))
    {
        const auto before = FindWindow(Product.Pid(), title, Target.Id);
        const auto ax = RequireForeground(Product, Target, title);
        if (!ax)
        {
            return {};
        }
        auto focus = std::make_unique<CaptureFocus>(Product.Pid(), ax.get());
        if (!focus->Unchanged() || !RequireForeground(Product, Target, title))
        {
            return {};
        }
        const auto deadline = Clock::now() + 4s;
        const unsigned request = ++Generation;
        __block CGImageRef image = nullptr;
        __block CGFloat scale = 0;
        __block CGRect region{};
        __block CGRect capturedBounds{};
        __block unsigned completed = 0;
        __block bool abandoned = false;
        __block bool finished = false;
        NSObject* const lock = [NSObject new];
        [SCShareableContent
            getShareableContentExcludingDesktopWindows:YES
                                   onScreenWindowsOnly:YES
                                     completionHandler:^(SCShareableContent* content, NSError* error) {
                                       for (SCWindow* window in content.windows)
                                       {
                                           if (error != nil || window.owningApplication.processID != before.Pid ||
                                               window.windowID != before.Id || window.windowLayer != 0 ||
                                               !CGRectEqualToRect(window.frame, before.Bounds))
                                           {
                                               continue;
                                           }
                                           SCContentFilter* const filter =
                                               [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
                                           SCStreamConfiguration* const config = [SCStreamConfiguration new];
                                           config.showsCursor = NO;
                                           config.ignoreShadowsSingleWindow = YES;
                                           config.colorSpaceName = kCGColorSpaceSRGB;
                                           const CGFloat backingScale = filter.pointPixelScale;
                                           const CGRect bounds = filter.contentRect;
                                           const CGRect windowBounds = window.frame;
                                           if (backingScale <= 0 || CGRectIsEmpty(bounds))
                                           {
                                               break;
                                           }
                                           config.width = static_cast<size_t>(CGRectGetWidth(bounds) * backingScale);
                                           config.height = static_cast<size_t>(CGRectGetHeight(bounds) * backingScale);
                                           [SCScreenshotManager
                                               captureImageWithFilter:filter
                                                        configuration:config
                                                    completionHandler:^(CGImageRef shot, NSError* captureError) {
                                                      @synchronized(lock)
                                                      {
                                                          if (!abandoned && shot != nullptr && captureError == nil)
                                                          {
                                                              image = CGImageRetain(shot);
                                                              scale = backingScale;
                                                              region = bounds;
                                                              capturedBounds = windowBounds;
                                                              completed = request;
                                                          }
                                                          finished = true;
                                                      }
                                                    }];
                                           return;
                                       }
                                       @synchronized(lock)
                                       {
                                           finished = true;
                                       }
                                     }];
        const auto finishedCapture = ^bool {
          @synchronized(lock)
          {
              return finished;
          }
        };
        bool uninterrupted = true;
        const bool received =
            WaitUntil(deadline,
                      [&]
                      {
                          uninterrupted =
                              focus->Unchanged() &&
                              CGRectEqualToRect(before.Bounds, FindWindow(Product.Pid(), title, Target.Id).Bounds) &&
                              RequireForeground(Product, Target, title) != nullptr;
                          return !uninterrupted || finishedCapture();
                      });
        // 把已排队的焦点通知送进观察器，再发布截图。
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        @synchronized(lock)
        {
            abandoned = true;
        }
        CFHandle<CGImageRef> captured{image};
        const auto after = FindWindow(Product.Pid(), title, Target.Id);
        if (!received ||
            ConfirmCapture(request, completed, deadline, uninterrupted && focus->Unchanged()) != Rejection::kNone ||
            !captured || !CGRectEqualToRect(capturedBounds, after.Bounds) || !RequireForeground(Product, Target, title))
        {
            return {};
        }
        return {
            .Image = std::move(captured),
            .Focus = std::move(focus),
            .Captured = after,
            .Scale = scale,
            .Region = region,
        };
    }

private:
    // 观察器只借用调用者管理的本轮进程。
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-const-or-ref-data-members)
    const Child& Product;
    Window Target;
    unsigned Generation = 0;
};

inline bool PublishPng(CGImageRef image, NSString* path, const auto& valid)
{
    if (image == nullptr || !valid() || [NSFileManager.defaultManager fileExistsAtPath:path] == YES)
    {
        return false;
    }
    NSMutableData* const bytes = [NSMutableData data];
    const CFHandle<CGImageDestinationRef> png{
        CGImageDestinationCreateWithData((__bridge CFMutableDataRef)bytes, CFSTR("public.png"), 1, nullptr)};
    if (!png)
    {
        return false;
    }
    CGImageDestinationAddImage(png.get(), image, nullptr);
    if (!CGImageDestinationFinalize(png.get()))
    {
        return false;
    }
    NSString* const stage = [path.stringByDeletingLastPathComponent
        stringByAppendingPathComponent:[@"." stringByAppendingString:NSUUID.UUID.UUIDString]];
    if ([bytes writeToFile:stage options:NSDataWritingWithoutOverwriting error:nil] == NO)
    {
        return false;
    }
    // 数据先写入本轮临时文件。复核完成后才以独占目标名发布。
    const bool published = valid() && link(stage.fileSystemRepresentation, path.fileSystemRepresentation) == 0;
    static_cast<void>(unlink(stage.fileSystemRepresentation));
    return published;
}

inline bool SaveFrame(const Child& child, NSString* title, const Frame& frame, NSString* directory, NSString* label,
                      const CaptureFocus* checkpoint = nullptr)
{
    const auto valid = [&]
    {
        // 编码与写盘在主线程完成，随后处理期间积累的 AX 通知。
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        const auto current = FindWindow(child.Pid(), title, frame.Captured.Id);
        return frame.Focus && frame.Focus->Unchanged() && (checkpoint == nullptr || checkpoint->Unchanged()) &&
               CGRectEqualToRect(frame.Captured.Bounds, current.Bounds) &&
               RequireForeground(child, frame.Captured, title) != nullptr;
    };
    NSString* const path = [directory stringByAppendingPathComponent:[label stringByAppendingString:@".png"]];
    if (!PublishPng(frame.Image.get(), path, valid))
    {
        return false;
    }
    const auto& window = frame.Captured;
    std::println("{}: pid={} window={} scale={} window-region=({},{},{},{}) capture-region=({},{},{},{})",
                 label.UTF8String, window.Pid, window.Id, frame.Scale, window.Bounds.origin.x, window.Bounds.origin.y,
                 window.Bounds.size.width, window.Bounds.size.height, frame.Region.origin.x, frame.Region.origin.y,
                 frame.Region.size.width, frame.Region.size.height);
    std::fflush(stdout);
    return true;
}
} // namespace pg::test::mac
