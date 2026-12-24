#include "WindowState.h"

namespace pg::window::detail
{
Status WindowState::Dispatch(std::chrono::milliseconds maximum)
{
    if (const auto open = CheckOpen(); !open)
    {
        return open;
    }
    if (maximum < std::chrono::milliseconds::zero())
    {
        return Fail(Failure::kInvalidArgument);
    }
    InNativeOperation = true;
    @autoreleasepool
    {
        static_cast<void>(RetryPointerRelease());
        constexpr int kMaximumEvents = 64;
        NSDate* const deadline =
            maximum == std::chrono::milliseconds::zero()
                ? NSDate.distantPast
                : [NSDate dateWithTimeIntervalSinceNow:std::chrono::duration<double>(maximum).count()];
        for (int index = 0; index < kMaximumEvents && DispatchResult; ++index)
        {
            NSEvent* const event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                      untilDate:index == 0 ? deadline : NSDate.distantPast
                                                         inMode:NSDefaultRunLoopMode
                                                        dequeue:YES];
            if (event == nil)
            {
                break;
            }
            DispatchEvent(event);
        }
        [NSApp updateWindows];
        Record(Refresh());
    }
    InNativeOperation = false;
    return TakeResult();
}
} // namespace pg::window::detail

namespace pg::window
{
Status Window::Pump() { return Wait(std::chrono::milliseconds::zero()); }

Status Window::Wait(std::chrono::milliseconds maximum) { return State->Dispatch(maximum); }
} // namespace pg::window
