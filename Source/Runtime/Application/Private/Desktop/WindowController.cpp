#include "WindowController.h"
#include "RequestQueue.h"
#include "Result.h"
#include "Window.h"
#include "WindowRequests.h"
#include "WindowTypes.h"
#include <PanguPlatform.h>
#ifdef __linux__
#include "NativeView.h"
#endif
#include <optional>
#include <utility>
#include <variant>

namespace pg::app::detail
{
namespace
{
struct Operation
{
    window::Control Control;
    bool Supported{};
};
Operation Translate(const WindowCommand& command, const window::Capabilities& caps)
{
    if (const auto* title = std::get_if<SetTitle>(&command))
    {
        return {.Control = title->Title, .Supported = caps.Title};
    }
    if (const auto* size = std::get_if<SetContentSize>(&command))
    {
        return {.Control = window::Extent{.Width = size->Width, .Height = size->Height}, .Supported = caps.Size};
    }
    if (const auto* mode = std::get_if<SetDisplayMode>(&command))
    {
        return {
            .Control = mode->Borderless ? window::Mode::kBorderless : window::Mode::kWindowed,
            .Supported = caps.Display,
        };
    }
    if (const auto* capture = std::get_if<SetMouseCapture>(&command))
    {
        return {.Control = window::Capture{capture->Enabled}, .Supported = caps.Capture};
    }
    return {.Control = window::RelativeMouse{std::get<SetRelativeMouse>(command).Enabled}, .Supported = caps.Relative};
}
std::optional<bool> PointerValue(const WindowCommand& command)
{
    if (const auto* capture = std::get_if<SetMouseCapture>(&command))
    {
        return capture->Enabled;
    }
    if (const auto* relative = std::get_if<SetRelativeMouse>(&command))
    {
        return relative->Enabled;
    }
    return std::nullopt;
}
bool SameOwner(const WindowPolicy& saved, const WindowPolicy& current)
{
    return current.Active && current.Focused && saved.SessionGeneration == current.SessionGeneration &&
           saved.SurfaceGeneration == current.SurfaceGeneration && saved.PointerEpoch == current.PointerEpoch;
}
} // namespace
#ifdef __linux__
Status NativeWindowDriver::CancelPendingPointer(bool capture, bool relative)
{
    return window::detail::BorrowNative(Surface).CancelPendingPointer(capture, relative);
}
#endif

Status WindowController::Drain()
{
    std::erase_if(InFlight, [&](const auto& entry) { return !Queue.IsPending(entry.first); });
    if (Exit != 0 && Queue.IsPending(Exit))
    {
        return {};
    }
    Exit = 0;
    Status result;
    for (const auto& pending : Queue.TakeReady())
    {
        if (std::holds_alternative<ExitGame>(pending.Command))
        {
            if (Queue.CanExecute(pending))
            {
                Exit = pending.Id;
                break;
            }
            continue;
        }
        const auto operation = Translate(pending.Command, Driver.Supported());
        const auto actual = Driver.Current();
        if (!Queue.CanExecute(pending))
        {
            continue;
        }
        if (!operation.Supported)
        {
            Queue.Finish(pending.Id, RequestState::kUnsupported, "Window driver does not support operation");
            continue;
        }
        const auto pointer = PointerValue(pending.Command);
        if (pointer.value_or(false) && (!actual.Focused || actual.Minimized))
        {
            Queue.Finish(pending.Id, RequestState::kRejected, "Native window does not have focus");
            continue;
        }
        if (const auto* capture = std::get_if<SetMouseCapture>(&pending.Command);
            capture != nullptr && Driver.HostOwnsCapture())
        {
            Queue.Finish(pending.Id, capture->Enabled ? RequestState::kRejected : RequestState::kSucceeded,
                         capture->Enabled ? "Host owns pointer capture" : "");
            continue;
        }
        auto& authority = std::holds_alternative<SetMouseCapture>(pending.Command) ? Capture : Relative;
        if (pointer)
        {
            if (!SameOwner(authority.Owner, pending.Policy) || authority.NativeGeneration != actual.Id)
            {
                authority = {};
            }
            authority.Owner = pending.Policy;
            authority.NativeGeneration = actual.Id;
            authority.Latest = pending.Id;
        }
        InFlight.emplace(pending.Id, Dispatched{.Pending = pending, .NativeGeneration = actual.Id});
        const auto applied = Driver.Apply(pending.Id, operation.Control);
        if (!applied)
        {
            // 未产生回执时也要解除屏障；同步回执可能已先完成票据。
            InFlight.erase(pending.Id);
            Queue.Finish(pending.Id, RequestState::kFailed, "Native operation failed before confirmation");
            if (pointer)
            {
                if (const auto corrected = Reconcile(); !corrected && result)
                {
                    result = corrected;
                }
            }
        }
    }
    return result;
}
Status WindowController::OnConfirmation(const window::Confirmation& confirmation)
{
    const auto token = confirmation.Token;
    auto const entry = InFlight.extract(token);
    if (entry.empty() || !Queue.IsPending(token))
    {
        return Reconcile();
    }
    const auto& pending = entry.mapped().Pending;
    const auto actual = Driver.Current();
    if (actual.Id != confirmation.Actual.Id || actual.Id != entry.mapped().NativeGeneration)
    {
        Queue.Finish(token, RequestState::kCanceled, "Native window changed");
        return Reconcile();
    }
    auto outcome = confirmation.Outcome;
    if (const auto* mode = std::get_if<SetDisplayMode>(&pending.Command))
    {
        auto policy = Queue.CurrentPolicy();
        policy.Windowed = confirmation.Actual.Display == window::Mode::kWindowed;
        Queue.Update(policy);
        if (outcome == window::Outcome::kSucceeded && mode->Borderless == policy.Windowed)
        {
            outcome = window::Outcome::kFailed;
        }
    }
    const auto pointer = PointerValue(pending.Command);
    if (pointer)
    {
        const bool capture = std::holds_alternative<SetMouseCapture>(pending.Command);
        auto& authority = capture ? Capture : Relative;
        if (authority.Latest == token && outcome == window::Outcome::kSucceeded)
        {
            if (*pointer != (capture ? confirmation.Actual.Captured : confirmation.Actual.Relative))
            {
                outcome = window::Outcome::kFailed;
            }
            else
            {
                authority.Enabled = *pointer;
            }
        }
    }
    switch (outcome)
    {
    case window::Outcome::kSucceeded:
        Queue.Finish(token, RequestState::kSucceeded, {});
        break;
    case window::Outcome::kFailed:
        Queue.Finish(token, RequestState::kFailed, "Native state change failed");
        break;
    case window::Outcome::kUnsupported:
        Queue.Finish(token, RequestState::kUnsupported, "Unsupported native control");
        break;
    }
    return pointer ? Reconcile() : Status{};
}
Status WindowController::Reconcile()
{
    const auto policy = Queue.CurrentPolicy();
    const auto actual = Driver.Current();
    const auto desired = [&](const Authorization& authorization, bool current)
    {
        if (!SameOwner(authorization.Owner, policy) || authorization.NativeGeneration != actual.Id || !actual.Focused ||
            actual.Minimized)
        {
            return false;
        }
        if (InFlight.contains(authorization.Latest) && Queue.IsPending(authorization.Latest))
        {
            // 平台可能已执行但尚未回执，旧确认不能代为执行或撤销本次请求。
            return current;
        }
        return authorization.Enabled;
    };
    Status result;
    const bool capture = desired(Capture, actual.Captured);
    if (actual.Captured != capture && !Driver.HostOwnsCapture())
    {
        result = Driver.Apply(0, window::Capture{capture});
    }
    const bool relative = desired(Relative, actual.Relative);
    if (actual.Relative != relative)
    {
        const auto adjusted = Driver.Apply(0, window::RelativeMouse{relative});
        if (result)
        {
            result = adjusted;
        }
    }
    return result;
}
Status WindowController::RevokePointer()
{
    const auto previous = Driver.Current();
    const bool hostOwnsCapture = Driver.HostOwnsCapture();
    const auto owns = [id = previous.Id](const Authorization& authority)
    { return authority.Latest != 0 && authority.NativeGeneration == id; };
    const bool capture = !hostOwnsCapture && owns(Capture);
    const bool relative = owns(Relative);
    Queue.RevokePointer();
    Capture = {};
    Relative = {};
    std::erase_if(InFlight, [&](const auto& entry) { return !Queue.IsPending(entry.first); });
    const auto canceled = capture || relative ? Driver.CancelPendingPointer(capture, relative) : Status{};
    const auto actual = Driver.Current();
    // 即使约束已由系统解除，也须使旧持有者隐藏的光标重新可见。
    Status visible;
    // macOS 的应用内捕获不持有相对模式设置，分别恢复试玩会话持有的显隐。
    const bool canRestoreVisibility = !hostOwnsCapture || (PG_PLATFORM_MACOS && relative);
    if (canRestoreVisibility && actual.Id != 0 && !actual.Relative && Driver.Supported().Relative)
    {
        visible = Driver.Apply(0, window::RelativeMouse{false});
    }
    const auto corrected = Reconcile();
    if (!canceled)
    {
        return canceled;
    }
    return visible ? corrected : visible;
}
bool WindowController::TakeExit() noexcept
{
    const auto token = std::exchange(Exit, 0);
    if (token == 0 || !Queue.IsPending(token))
    {
        return false;
    }
    Queue.Finish(token, RequestState::kSucceeded, {});
    Queue.End();
    return true;
}
} // namespace pg::app::detail
