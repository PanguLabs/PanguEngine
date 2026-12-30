#include "MacWindowPixel.h"

#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <print>
#include <string>

namespace
{
[[noreturn]] void Finish(int status) noexcept
{
    // 回调和超时共用单次采样进程，刷新输出后直接结束。
    std::fflush(stdout);
    std::fflush(stderr);
    std::_Exit(status);
}

int PrintCenterColor(CGImageRef image)
{
    const auto pixel = pg::test::ReadSrgbCenter(image);
    if (!pixel)
    {
        std::fputs("Could not read the window center in sRGB.\n", stderr);
        return EXIT_FAILURE;
    }
    std::println("#{:02X}{:02X}{:02X}", pixel->at(0), pixel->at(1), pixel->at(2));
    return EXIT_SUCCESS;
}

bool Visible(pid_t pid, CGWindowID window, CGRect bounds)
{
    NSArray<NSDictionary*>* windows =
        CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary* info in windows)
    {
        if ([info[(__bridge NSString*)kCGWindowNumber] unsignedIntValue] == window)
        {
            return [info[(__bridge NSString*)kCGWindowOwnerPID] intValue] == pid;
        }
        CGRect other{};
        if (CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)info[(__bridge NSString*)kCGWindowBounds],
                                                   &other) &&
            CGRectIntersectsRect(other, bounds))
        {
            return false;
        }
    }
    return false;
}

int PrintOriginColors(CGImageRef image, SCWindow* window, NSArray<NSString*>* points) API_AVAILABLE(macos(14.0))
{
    const auto width = CGImageGetWidth(image);
    const auto height = CGImageGetHeight(image);
    // OriginGame 为 640 × 480 客户区，窗口捕获还包含标题栏。
    const auto client = width * 3 / 4;
    if (height < client || !Visible(window.owningApplication.processID, window.windowID, window.frame))
    {
        return EXIT_FAILURE;
    }
    std::string colors;
    for (NSUInteger index = 0; index + 1 < points.count; index += 2)
    {
        const auto pixel = pg::test::ReadSrgbPixel(image, width * points[index].integerValue / 100,
                                                   height - client + client * points[index + 1].integerValue / 100);
        if (!pixel)
        {
            return EXIT_FAILURE;
        }
        colors +=
            std::format("{}{:02X}{:02X}{:02X}", colors.empty() ? "" : ",", pixel->at(0), pixel->at(1), pixel->at(2));
    }
    std::println("{} {}", window.windowID, colors);
    return EXIT_SUCCESS;
}

void SampleWindow(pid_t pid, SCShareableContent* content, NSError* error, NSArray<NSString*>* points)
    API_AVAILABLE(macos(14.0))
{
    if (error != nil)
    {
        std::println(stderr, "Window enumeration failed: {}", error.localizedDescription.UTF8String);
        Finish(EXIT_FAILURE);
    }
    for (SCWindow* window in content.windows)
    {
        if (window.owningApplication.processID != pid || window.windowLayer != 0 ||
            [window.title isEqualToString:(points != nil ? @"OriginGame" : @"Pangu Application")] == NO)
        {
            continue;
        }
        if (points != nil && !Visible(pid, window.windowID, window.frame))
        {
            Finish(EXIT_FAILURE);
        }
        SCContentFilter* const filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
        SCStreamConfiguration* const config = [SCStreamConfiguration new];
        config.showsCursor = NO;
        config.ignoreShadowsSingleWindow = YES;
        config.colorSpaceName = kCGColorSpaceSRGB;
        if (points != nil)
        {
            config.width = static_cast<std::size_t>(window.frame.size.width);
            config.height = static_cast<std::size_t>(window.frame.size.height);
        }
        const auto captured = ^(CGImageRef image, NSError* captureError) {
          if (image == nullptr || captureError != nil)
          {
              std::fputs("Window capture failed.\n", stderr);
              Finish(EXIT_FAILURE);
          }
          Finish(points != nil ? PrintOriginColors(image, window, points) : PrintCenterColor(image));
        };
        [SCScreenshotManager captureImageWithFilter:filter configuration:config completionHandler:captured];
        return;
    }
    // 窗口映射可能晚于首批呈现调用，交由观察器在期限内重试。
    std::puts("window-pending");
    Finish(EXIT_SUCCESS);
}
} // namespace

int main()
{
    @autoreleasepool
    {
        NSArray<NSString*>* const arguments = NSProcessInfo.processInfo.arguments;
        if ((arguments.count != 2 && arguments.count != 3) || arguments[1].intValue <= 0)
        {
            return EXIT_FAILURE;
        }
        const pid_t pid = arguments[1].intValue;
        NSArray<NSString*>* points = arguments.count == 3 ? [arguments[2] componentsSeparatedByString:@","] : nil;
        if (!CGPreflightScreenCaptureAccess())
        {
            std::fputs("Pixel sampling requires Screen Recording permission.\n", stderr);
            return EXIT_FAILURE;
        }
        if (@available(macOS 14.0, *))
        {
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
              std::fputs("Window capture timed out.\n", stderr);
              Finish(EXIT_FAILURE);
            });
            const auto enumerated = ^(SCShareableContent* content, NSError* error) {
              SampleWindow(pid, content, error, points);
            };
            [SCShareableContent getShareableContentExcludingDesktopWindows:YES
                                                       onScreenWindowsOnly:YES
                                                         completionHandler:enumerated];
            dispatch_main();
        }
        std::fputs("Window sampling requires macOS 14 or later.\n", stderr);
        return EXIT_FAILURE;
    }
}
