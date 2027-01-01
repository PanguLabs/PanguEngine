#include "../Renderer/Acceptance/MacWindowObserver.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
using namespace pg::test::mac;
using Rgb = std::array<int, 3>;

bool Contains(NSString* text, NSString* needle) { return text != nil && [text containsString:needle] == YES; }

bool Signal(NSString* directory, NSString* name)
{
    return [NSFileManager.defaultManager createFileAtPath:[directory stringByAppendingPathComponent:name]
                                                 contents:nil
                                               attributes:nil] == YES;
}

struct Counts
{
    NSUInteger Steps{};
    NSUInteger Presents{};

    bool operator==(const Counts&) const = default;
};

Counts CountProgress(NSString* log)
{
    if (log == nil)
    {
        return {};
    }
    return {
        .Steps = [log componentsSeparatedByString:@"window-stepped "].count - 1,
        .Presents = [log componentsSeparatedByString:@"window-presented\n"].count - 1,
    };
}

bool PanelMatches(const Frame& frame, bool changed)
{
    if (!frame.Image)
    {
        return false;
    }
    const Rgb left = changed ? Rgb{0x1e, 0x5b, 0xde} : Rgb{0xe8, 0x2d, 0x1c};
    const Rgb right = changed ? Rgb{0x36, 0xd2, 0x8f} : Rgb{0xff, 0xb4, 0x33};
    const auto matches = [&](double x, double y, const Rgb& expected)
    {
        const auto width = static_cast<double>(CGImageGetWidth(frame.Image.get()));
        const auto height = static_cast<double>(CGImageGetHeight(frame.Image.get()));
        const auto pixel = pg::test::ReadSrgbPixel(frame.Image.get(), static_cast<std::size_t>(width * x),
                                                   static_cast<std::size_t>(height * y));
        if (!pixel)
        {
            return false;
        }
        const Rgb sample{pixel->at(0), pixel->at(1), pixel->at(2)};
        return std::ranges::equal(sample, expected,
                                  [](int actual, int wanted) { return std::abs(actual - wanted) <= 4; });
    };
    return matches(.33, .36, left) && matches(.50, .50, right) && matches(.67, .64, right) &&
           matches(.11, .11, Rgb{}) && matches(.88, .88, Rgb{});
}

bool Picture(const Child& child, Observer& observer, NSString* title, NSString* directory, NSString* label,
             bool changed = false) API_AVAILABLE(macos(14.0))
{
    bool saved = false;
    static_cast<void>(WaitUntil(Clock::now() + 15s,
                                [&]
                                {
                                    if (!child.Running())
                                    {
                                        return true;
                                    }
                                    const Frame frame = observer.Capture(title);
                                    if (PanelMatches(frame, changed))
                                    {
                                        saved = SaveFrame(child, title, frame, directory, label);
                                        return true;
                                    }
                                    return false;
                                }));
    return saved;
}

bool Geometry(const Observer& observer, CGSize expected, bool fullscreen)
{
    const auto bounds = observer.TargetWindow().Bounds;
    if (fullscreen)
    {
        CGDirectDisplayID display{};
        uint32_t count = 0;
        return CGGetDisplaysWithRect(bounds, 1, &display, &count) == kCGErrorSuccess && count == 1 &&
               CGRectEqualToRect(bounds, CGDisplayBounds(display));
    }
    constexpr NSWindowStyleMask kStyle = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                         NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    const auto rect = [NSWindow contentRectForFrameRect:bounds styleMask:kStyle];
    std::println("content region {}x{}", rect.size.width, rect.size.height);
    return CGSizeEqualToSize(rect.size, expected);
}

bool Request(const Child& child, const Observer& observer, NSString* title, NSString* directory, NSString* command)
{
    if (!RequireForeground(child, observer.TargetWindow(), title) || !Signal(directory, command))
    {
        return false;
    }
    const auto prefix = [NSString stringWithFormat:@"request=%@ id=", command];
    bool confirmed = false;
    static_cast<void>(WaitUntil(Clock::now() + 10s,
                                [&]
                                {
                                    for (NSString* line in [child.ReadLog() componentsSeparatedByString:@"\n"])
                                    {
                                        if ([line hasPrefix:prefix] == YES)
                                        {
                                            confirmed = Contains(line, @" confirmed=true ");
                                            std::println("{}", line.UTF8String);
                                            return true;
                                        }
                                    }
                                    return !child.Running();
                                }));
    return confirmed;
}

bool Activate(const Child& child, Observer& observer, NSString* title) API_AVAILABLE(macos(14.0))
{
    if (!child.Running())
    {
        return false;
    }
    NSRunningApplication* const product = [NSRunningApplication runningApplicationWithProcessIdentifier:child.Pid()];
    if (product == nil)
    {
        return false;
    }
    [NSApp yieldActivationToApplication:product];
    return [product activateWithOptions:0] == YES && observer.Bind(title);
}

bool ExerciseFocus(const Child& child, Observer& observer, NSString* title) API_AVAILABLE(macos(14.0))
{
    if (!RequireForeground(child, observer.TargetWindow(), title))
    {
        return false;
    }
    // 诱饵同名，普通失焦时目标仍映射在桌面。
    NSWindow* const decoy = [[NSWindow alloc] initWithContentRect:NSMakeRect(40, 40, 180, 100)
                                                        styleMask:NSWindowStyleMaskTitled
                                                          backing:NSBackingStoreBuffered
                                                            defer:NO];
    decoy.title = title;
    [decoy makeKeyAndOrderFront:nil];
    [NSApp activate];
    const bool lost =
        WaitUntil(Clock::now() + 5s,
                  [&]
                  {
                      return NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == getpid() &&
                             decoy.isKeyWindow && Contains(child.ReadLog(), @"window-focus-lost");
                  });
    const Counts before = CountProgress(child.ReadLog());
    const bool advanced = lost && WaitUntil(Clock::now() + 3s,
                                            [&]
                                            {
                                                const Counts now = CountProgress(child.ReadLog());
                                                return now.Steps > before.Steps && now.Presents > before.Presents;
                                            });
    const Counts after = CountProgress(child.ReadLog());
    const bool isolated = !RequireForeground(child, observer.TargetWindow(), title) &&
                          observer.Capture(title).Image == nullptr &&
                          FindWindow(child.Pid(), title, observer.TargetWindow().Id).Id != 0 &&
                          !Contains(child.ReadLog(), @"window-suspended");
    [decoy orderOut:nil];
    if (!advanced || !isolated)
    {
        return false;
    }
    std::println("visible focus loss: steps +{}, presents +{}", after.Steps - before.Steps,
                 after.Presents - before.Presents);
    return Activate(child, observer, title);
}

struct ResumeTrace
{
    long long Restored{};
    long long Step{};
    long long Presented{};
};

std::optional<ResumeTrace> FirstResume(NSString* log)
{
    const NSRange marker = [log rangeOfString:@"window-restored t-us=" options:NSBackwardsSearch];
    if (log == nil || marker.location == NSNotFound)
    {
        return std::nullopt;
    }
    NSString* const resumed = [log substringFromIndex:marker.location];
    const NSRange reset = [resumed rangeOfString:@"window-resume-elapsed-us=0\n"];
    const NSRange step = [resumed rangeOfString:@"window-stepped t-us="];
    const NSRange present = [resumed rangeOfString:@"window-presented\n"];
    const NSRange firstPresent = [resumed rangeOfString:@"window-presented\nwindow-first-resume-present t-us="];
    if (step.location == NSNotFound || present.location == NSNotFound || reset.location >= step.location ||
        reset.location >= present.location || firstPresent.location != present.location ||
        CountProgress(resumed).Presents != 1)
    {
        return std::nullopt;
    }
    NSString* const frame = [resumed substringFromIndex:NSMaxRange(firstPresent)];
    const ResumeTrace result{
        .Restored = [[log substringFromIndex:NSMaxRange(marker)] longLongValue],
        .Step = [[resumed substringFromIndex:NSMaxRange(step)] longLongValue],
        .Presented = frame.longLongValue,
    };
    if (result.Restored <= 0 || result.Step < result.Restored || result.Presented < result.Restored ||
        !Contains([[frame componentsSeparatedByString:@"\n"] firstObject], @" material=Textures/tile.png"))
    {
        return std::nullopt;
    }
    return result;
}

int TestFirstResume()
{
    NSString* const correct = @"window-restored t-us=90\nwindow-resume-elapsed-us=0\n"
                               "window-presented\nwindow-first-resume-present t-us=92 material=Textures/tile.png\n"
                               "window-stepped t-us=110 dt-s=0.016\n";
    const bool clean = FirstResume(correct).has_value();
    const bool extraFrame = FirstResume([correct stringByAppendingString:@"window-presented\n"]).has_value();
    const bool oldMaterial = FirstResume([correct stringByReplacingOccurrencesOfString:@"Textures/tile.png"
                                                                            withString:@"Textures/brick.png"])
                                 .has_value();
    const bool oldStep = FirstResume([correct stringByReplacingOccurrencesOfString:@"window-stepped t-us=110"
                                                                        withString:@"window-stepped t-us=89"])
                             .has_value();
    const bool lateReset = FirstResume(@"window-restored t-us=90\nwindow-stepped t-us=91 dt-s=0.016\n"
                                        "window-resume-elapsed-us=0\nwindow-presented\n"
                                        "window-first-resume-present t-us=92 material=Textures/tile.png\n")
                               .has_value();
    if (!clean || extraFrame || oldMaterial || oldStep || lateReset)
    {
        return Fail("first restored frame and step controls");
    }
    std::puts("first restored frame controls: verified held first frame, rejected extra frame, stale material, "
              "stale step and late clock reset");
    return EXIT_SUCCESS;
}
bool ExerciseMinimize(const Child& child, Observer& observer, NSString* title, NSString* directory)
    API_AVAILABLE(macos(14.0))
{
    const auto ax = RequireForeground(child, observer.TargetWindow(), title);
    if (!ax || AXUIElementSetAttributeValue(ax.get(), kAXMinimizedAttribute, kCFBooleanTrue) != kAXErrorSuccess ||
        !WaitUntil(Clock::now() + 6s,
                   [&]
                   {
                       const auto minimized = Attribute(ax.get(), kAXMinimizedAttribute);
                       return minimized.get() == kCFBooleanTrue && Contains(child.ReadLog(), @"window-suspended\n");
                   }))
    {
        return false;
    }
    NSString* const suspendedLog = child.ReadLog();
    const NSRange suspended = [suspendedLog rangeOfString:@"window-suspended\n" options:NSBackwardsSearch];
    if (suspendedLog == nil || suspended.location == NSNotFound ||
        CountProgress([suspendedLog substringFromIndex:NSMaxRange(suspended)]) != Counts{})
    {
        return false;
    }
    const Counts paused = CountProgress(suspendedLog);
    const bool changedWhilePaused =
        WaitUntil(Clock::now() + 1s,
                  [&]
                  {
                      return !child.Running() || CountProgress(child.ReadLog()) != paused ||
                             Contains(child.ReadLog(), @"window-restored t-us=") ||
                             FindWindow(child.Pid(), title, observer.TargetWindow().Id).Id != 0;
                  });
    if (changedWhilePaused || !Signal(directory, @"restored-frame"))
    {
        return false;
    }
    std::println("minimized: steps={} presents={}, unchanged for one second", paused.Steps, paused.Presents);

    // 恢复只使用最小化前确认并保留的 AX 窗口对象。
    pid_t owner = 0;
    if (!child.Running() || AXIsProcessTrusted() == 0U || AXUIElementGetPid(ax.get(), &owner) != kAXErrorSuccess ||
        owner != child.Pid() ||
        AXUIElementSetAttributeValue(ax.get(), kAXMinimizedAttribute, kCFBooleanFalse) != kAXErrorSuccess ||
        !Activate(child, observer, title))
    {
        return false;
    }
    if (!WaitUntil(Clock::now() + 10s,
                   [&] { return Contains(child.ReadLog(), @"window-first-resume-present t-us="); }) ||
        !Picture(child, observer, title, directory, @"first-resumed-frame", true))
    {
        return false;
    }
    std::optional<ResumeTrace> resume;
    static_cast<void>(WaitUntil(Clock::now() + 3s,
                                [&]
                                {
                                    resume = FirstResume(child.ReadLog());
                                    return resume.has_value() || !child.Running();
                                }));
    if (!resume || !Signal(directory, @"resume-frame-sampled"))
    {
        return false;
    }
    std::println("resume: elapsed-us=0 restored-t-us={} first-step-t-us={} first-step-after-restore-us={} "
                 "first-present-t-us={}",
                 resume->Restored, resume->Step, resume->Step - resume->Restored, resume->Presented);
    return true;
}

bool Exercise(const Child& child, Observer& observer, NSString* title, NSString* directory, CGSize extent)
    API_AVAILABLE(macos(14.0))
{
    NSString* const renamed = @"Window Game";
    if (!Request(child, observer, title, directory, @"title") || !observer.Bind(renamed) ||
        !Request(child, observer, renamed, directory, @"borderless") || !observer.Bind(renamed) ||
        !Geometry(observer, {}, true) || !Picture(child, observer, renamed, directory, @"fullscreen", true) ||
        !Request(child, observer, renamed, directory, @"windowed") || !observer.Bind(renamed) ||
        !Geometry(observer, extent, false) || !Request(child, observer, renamed, directory, @"size") ||
        !observer.Bind(renamed) || !Geometry(observer, {.width = 800, .height = 600}, false) ||
        !Picture(child, observer, renamed, directory, @"resized"))
    {
        Fail("Game title, fullscreen, windowed restoration or resize");
        return false;
    }
    return ExerciseFocus(child, observer, renamed) && ExerciseMinimize(child, observer, renamed, directory);
}

bool Observe(NSString* executable, NSString* directory, NSString* title, CGSize extent, bool override, bool exercise)
    API_AVAILABLE(macos(14.0))
{
    Child child;
    NSMutableDictionary* const environment = [NSProcessInfo.processInfo.environment mutableCopy];
    NSString* const home = [directory stringByAppendingPathComponent:@"Home"];
    environment[@"HOME"] = home;
    environment[@"CFFIXED_USER_HOME"] = home;
    environment[@"PANGU_TRACE_WINDOW_EVENTS"] = @"1";
    NSArray* const arguments = override ? @[ @"--scene", @"/Game/Scenes/window.scene", @"--width", @"880" ]
                                        : @[ @"--scene", @"/Game/Scenes/window.scene" ];
    if (!FreshDirectory(directory) || !FreshDirectory(home) || !Signal(directory, @"observe-window") ||
        !Signal(directory, @"observe-window-scene") || !child.Start(executable, arguments, directory, environment))
    {
        return false;
    }
    Observer observer{child};
    if (!observer.Bind(title) || !Geometry(observer, extent, false) ||
        !Picture(child, observer, title, directory, @"initial"))
    {
        return false;
    }
    if (exercise && !Exercise(child, observer, title, directory, extent))
    {
        return false;
    }
    const auto window = RequireForeground(child, observer.TargetWindow(), exercise ? @"Window Game" : title);
    const auto button = Attribute(window.get(), kAXCloseButtonAttribute);
    if (!button || CFGetTypeID(button.get()) != AXUIElementGetTypeID() ||
        AXUIElementPerformAction(static_cast<AXUIElementRef>(button.get()), kAXPressAction) != kAXErrorSuccess ||
        !WaitUntil(Clock::now() + 15s, [&] { return !child.Running(); }))
    {
        return false;
    }
    return child.ExitedNormally();
}
} // namespace

int main()
{
    @autoreleasepool
    {
        NSArray<NSString*>* const args = NSProcessInfo.processInfo.arguments;
        if (args.count == 2 && [args[1] isEqualToString:@"--test-restored-frame"] == YES)
        {
            return TestFirstResume();
        }
        if (args.count == 2 && [args[1] isEqualToString:@"--preflight"] == YES)
        {
            return Preflight() ? EXIT_SUCCESS : 77;
        }
        if (args.count != 4)
        {
            return Fail("expected executable, result directory and Default or Configured");
        }
        if (@available(macOS 14.0, *))
        {
            [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyRegular];
            if ([args[3] isEqualToString:@"Default"] == YES)
            {
                return Observe(args[1], [args[2] stringByAppendingPathComponent:@"Default"], @"Pangu Application",
                               {.width = 720, .height = 480}, false, false)
                           ? EXIT_SUCCESS
                           : Fail("default Game");
            }
            if ([args[3] isEqualToString:@"Configured"] == YES)
            {
                return Observe(args[1], [args[2] stringByAppendingPathComponent:@"Configured"], @"Window Fixture",
                               {.width = 960, .height = 540}, false, true) &&
                               Observe(args[1], [args[2] stringByAppendingPathComponent:@"Override"], @"Window Fixture",
                                       {.width = 880, .height = 540}, true, false)
                           ? EXIT_SUCCESS
                           : Fail("configured Game or command-line override");
            }
        }
        return Fail("unsupported AppKit observation mode");
    }
}
