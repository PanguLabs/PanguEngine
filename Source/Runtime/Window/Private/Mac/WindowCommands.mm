#include "WindowState.h"

#include <limits>

namespace pg::window::detail
{
bool IsValidContentExtent(Extent content) noexcept
{
    constexpr auto kMaximumContent = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
    return content.Width > 0 && content.Height > 0 && content.Width <= kMaximumContent &&
           content.Height <= kMaximumContent;
}

NSString* ToNSString(std::string_view text)
{
    if (text.contains('\0'))
    {
        return nil;
    }
    return text.empty() ? @""
                        : [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

void WindowState::ApplyInitialFullscreen()
{
    BeginInitialFullscreen();
    ToggleNativeFullscreen(Mode::kBorderless);
}

void WindowState::ApplyMode(std::uint64_t token, Mode target)
{
    if (BeginModeChange(token, target))
    {
        ToggleNativeFullscreen(target);
    }
}

void WindowState::ToggleNativeFullscreen(Mode target)
{
    if (Handle.miniaturized == YES)
    {
        FinishModeChange(target, Actual.Display, Fail(Failure::kBusy));
        return;
    }
    if (Handle.screen == nil || (Handle.collectionBehavior & NSWindowCollectionBehaviorFullScreenPrimary) == 0)
    {
        FinishModeChange(target, Actual.Display, Fail(Failure::kUnsupported), Outcome::kUnsupported);
        return;
    }
    NativeModeWillChange(target);
    [Handle toggleFullScreen:nil];
}

void WindowState::NativeModeWillChange(Mode target)
{
    if (!PendingMode)
    {
        if (target == Actual.Display)
        {
            return;
        }
        PendingMode = ModeRequest{.Token = std::nullopt, .Target = target};
    }
    if (PendingMode->Target == target && target == Mode::kBorderless && !WindowedContent)
    {
        WindowedContent = [Handle contentRectForFrameRect:Handle.frame];
    }
}

void WindowState::NativeModeDidChange(Mode target, bool succeeded)
{
    if (!PendingMode || PendingMode->Target != target)
    {
        return;
    }
    const Mode observed = (Handle.styleMask & NSWindowStyleMaskFullScreen) != 0 ? Mode::kBorderless : Mode::kWindowed;
    if (observed == Mode::kWindowed && WindowedContent)
    {
        const NSRect content = *WindowedContent;
        WindowedContent.reset();
        [Handle setFrame:[Handle frameRectForContentRect:content] display:YES];
        succeeded = succeeded && NSEqualRects([Handle contentRectForFrameRect:Handle.frame], content) == YES;
    }
    const auto refreshed = Refresh();
    FinishModeChange(target, observed, succeeded ? refreshed : Fail(Failure::kNative));
}

namespace
{
Status SetTitle(NSWindow* handle, std::string_view title)
{
    NSString* const nativeTitle = ToNSString(title);
    if (nativeTitle == nil)
    {
        return Fail(Failure::kInvalidArgument);
    }
    handle.title = nativeTitle;
    return [handle.title isEqualToString:nativeTitle] == YES ? Status{} : Fail(Failure::kNative);
}

void Resize(WindowState& state, std::uint64_t token, Extent content)
{
    if (state.PendingMode || state.Actual.Display != Mode::kWindowed || state.Actual.Minimized)
    {
        state.CompleteControl(token, Fail(Failure::kBusy));
        return;
    }
    if (!state.Resizable)
    {
        state.CompleteControl(token, Fail(Failure::kUnsupported), Outcome::kUnsupported);
        return;
    }
    if (!IsValidContentExtent(content))
    {
        state.CompleteControl(token, Fail(Failure::kInvalidArgument));
        return;
    }
    [state.Handle setContentSize:NSMakeSize(content.Width, content.Height)];
    const auto refreshed = state.Refresh();
    state.CompleteControl(token, refreshed && state.Actual.Content != content ? Fail(Failure::kNative) : refreshed);
}
} // namespace
} // namespace pg::window::detail

namespace pg::window
{
Status Window::Apply(std::uint64_t token, const Control& control)
{
    @autoreleasepool
    {
        if (const auto open = State->CheckOpen(); !open)
        {
            return open;
        }
        State->InNativeOperation = true;
        if (const auto* title = std::get_if<std::string>(&control))
        {
            State->CompleteControl(token, detail::SetTitle(State->Handle, *title));
        }
        else if (const auto* content = std::get_if<Extent>(&control))
        {
            detail::Resize(*State, token, *content);
        }
        else if (const auto* mode = std::get_if<Mode>(&control))
        {
            State->ApplyMode(token, *mode);
        }
        else if (const auto* capture = std::get_if<Capture>(&control))
        {
            State->CompleteControl(token, State->ApplyCapture(capture->Enabled, token == 0));
        }
        else
        {
            // 宿主无票据的撤销可延迟到后续事件泵。失败的用户请求仍需要失败回执。
            State->CompleteControl(token, State->ApplyRelative(std::get<RelativeMouse>(control).Enabled, token == 0));
        }
        State->InNativeOperation = false;
        return State->TakeResult();
    }
}
} // namespace pg::window
