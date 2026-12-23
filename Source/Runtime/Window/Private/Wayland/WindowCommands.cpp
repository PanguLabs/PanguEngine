#include "Configuration.h"
#include "WindowState.h"
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <libdecor.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <wayland-client-protocol.h>

namespace pg::window::detail
{
Status WindowState::ValidateResize(Extent content) const
{
    if (PendingMode)
    {
        return Fail(Failure::kBusy);
    }
    if (!IsValidContentExtent(content) || Events.Actual.Display != Mode::kWindowed ||
        (Native.Frame && (Events.Actual.Content == Extent{} || !libdecor_frame_is_floating(Native.Frame.get()))))
    {
        return Fail(Failure::kInvalidArgument);
    }
    return {};
}

Result<bool> WindowState::BeginModeChange(std::uint64_t token, Mode mode, std::chrono::steady_clock::time_point now)
{
    if (PendingMode)
    {
        return Fail(Failure::kBusy);
    }
    if (mode != Mode::kWindowed && mode != Mode::kBorderless)
    {
        return Fail(Failure::kInvalidArgument);
    }
    if (Events.Actual.Display == mode && !TimedOutNativeMode)
    {
        return false;
    }
    constexpr std::chrono::seconds kModeTimeout{2};
    PendingMode = ModeRequest{.Token = token, .Target = mode, .Deadline = now + kModeTimeout};
    return true;
}

void WindowState::FailModeChange() { FinishModeChange(Outcome::kFailed); }

void WindowState::FinishModeChange(Outcome outcome)
{
    ModeReversalSync.reset();
    if (const auto request = std::exchange(PendingMode, std::nullopt))
    {
        Events.Confirm(request->Token, outcome);
    }
}

void WindowState::ConfirmModeIfReady()
{
    if (PendingMode && PendingMode->ObservedTarget && !TimedOutNativeMode)
    {
        FinishModeChange(Outcome::kSucceeded);
    }
}

void WindowState::ObserveConfiguredMode()
{
    if (Events.Actual.Display == TimedOutNativeMode)
    {
        TimedOutNativeMode.reset();
    }
    if (PendingMode)
    {
        PendingMode->ObservedTarget = Events.Actual.Display == PendingMode->Target;
        ConfirmModeIfReady();
    }
}

void WindowState::ModeReversalSynced()
{
    ModeReversalSync.reset();
    // sync 证明合成器已处理反向命令。只有 configure 才能确认实际模式。
    TimedOutNativeMode.reset();
    ConfirmModeIfReady();
}

Status WindowState::StartModeReversalSync()
{
    if (!TimedOutNativeMode || !PendingMode || PendingMode->Target != Events.Actual.Display)
    {
        return {};
    }

    // 超时命令的结果可能尚在途中，或已被合成器拒绝、合并。同步点排在反向命令之后。
    ModeReversalSync.reset(wl_display_sync(Native.Connection.get()));
    static constexpr wl_callback_listener kModeSynced{
        .done = [](void* data, wl_callback*, std::uint32_t) { static_cast<WindowState*>(data)->ModeReversalSynced(); },
    };
    if (!ModeReversalSync || wl_callback_add_listener(ModeReversalSync.get(), &kModeSynced, this) < 0)
    {
        return Fail(Failure::kDispatch);
    }
    return {};
}

void WindowState::CheckModeTimeout(std::chrono::steady_clock::time_point now)
{
    if (PendingMode && now >= PendingMode->Deadline)
    {
        if (PendingMode->Target != Events.Actual.Display)
        {
            TimedOutNativeMode = PendingMode->Target;
        }
        FailModeChange();
    }
}

namespace
{
[[nodiscard]] Status Resize(WindowState& state, Extent content)
{
    if (auto result = state.ValidateResize(content); !result)
    {
        return result;
    }
    const std::unique_ptr<libdecor_state, WaylandDeleter<libdecor_state_free>> size{
        libdecor_state_new(static_cast<int>(content.Width), static_cast<int>(content.Height))};
    if (!size)
    {
        return Fail(Failure::kDecoration);
    }
    state.CommitConfiguration(content, std::nullopt,
                              [&] { libdecor_frame_commit(state.Native.Frame.get(), size.get(), nullptr); });
    return {};
}
} // namespace
} // namespace pg::window::detail

namespace pg::window
{
Capabilities Window::Supported() const noexcept
{
    auto caps = State->PointerSupported();
    caps.Title = true;
    caps.Size = State->Resizable;
    caps.Display = true;
    return caps;
}

Status Window::Apply(std::uint64_t token, const Control& control)
{
    if (auto result = State->CheckIdle(); !result)
    {
        return result;
    }
    auto* frame = State->Native.Frame.get();
    if (frame == nullptr)
    {
        return detail::Fail(detail::Failure::kClosed);
    }
    if (std::holds_alternative<Capture>(control) || std::holds_alternative<RelativeMouse>(control))
    {
        return State->ApplyPointer(token, control);
    }
    const detail::DecorationDispatch dispatch(*State);
    auto& events = State->Events;
    Status result;
    bool supported = true;
    const auto failures = State->DecorationFailures;
    if (const auto* title = std::get_if<std::string>(&control))
    {
        if (title->contains('\0'))
        {
            result = detail::Fail(detail::Failure::kInvalidArgument);
        }
        else
        {
            libdecor_frame_set_title(frame, title->c_str());
        }
    }
    else if (const auto* content = std::get_if<Extent>(&control))
    {
        supported = State->Resizable;
        if (supported)
        {
            result = detail::Resize(*State, *content);
        }
    }
    else if (const auto* mode = std::get_if<Mode>(&control))
    {
        const auto change = State->BeginModeChange(token, *mode, std::chrono::steady_clock::now());
        if (!change)
        {
            result = std::unexpected(change.error());
        }
        else if (*change)
        {
            if (*mode == Mode::kBorderless)
            {
                libdecor_frame_set_fullscreen(frame, nullptr);
            }
            else
            {
                libdecor_frame_unset_fullscreen(frame);
            }
            if (State->DecorationFailures != failures)
            {
                State->FailModeChange();
            }
            else if (const auto sync = State->StartModeReversalSync(); !sync)
            {
                events.Record(sync);
                State->FailModeChange();
            }
            return events.TakeResult();
        }
    }

    const bool failed = !result || State->DecorationFailures != failures || !events.DispatchResult;
    auto outcome = supported ? Outcome::kSucceeded : Outcome::kUnsupported;
    if (failed)
    {
        outcome = Outcome::kFailed;
    }
    events.Confirm(token, outcome);
    const auto dispatched = events.TakeResult();
    if (token != 0 || !dispatched)
    {
        return dispatched;
    }
    return supported ? result : detail::Fail(detail::Failure::kInvalidArgument);
}
} // namespace pg::window
