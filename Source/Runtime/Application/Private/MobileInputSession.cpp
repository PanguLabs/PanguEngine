#include "MobileInputSession.h"

#include <GameEntry.h>
#include <InputAssets.h>
#include <InputEvent.h>
#include <WindowRequests.h>
#include <utility>
#include <variant>

namespace pg::app::detail
{
Status MobileInputSession::Start(const engine::EngineHost& host, const input::MappingBundle& bundle)
{
    if (const auto started = Session.Start(host, Inputs, bundle, false); !started)
    {
        return started;
    }
    auto policy = Session.Queue().CurrentPolicy();
    policy.SupportsTitle = false;
    policy.SupportsSize = false;
    policy.SupportsMode = false;
    policy.SupportsCapture = false;
    policy.SupportsRelativeMouse = false;
    Session.Queue().Update(policy);
    if (const auto suspended = Inputs.SetSuspended(Session.Context(), true); !suspended)
    {
        Session.FinishStop();
        return suspended;
    }
    Active = true;
    return {};
}

Status MobileInputSession::SetState(bool resumed, bool drawable, bool focused)
{
    if (!Active)
    {
        return {};
    }
    const bool suspended = !resumed || !drawable;
    const bool receivesInput = focused && !suspended;
    if (suspended != Suspended)
    {
        if (const auto changed = Inputs.SetSuspended(Session.Context(), suspended); !changed)
        {
            return changed;
        }
        Suspended = suspended;
        ClockReset = true;
    }
    if (receivesInput != Focused)
    {
        const auto changed = receivesInput ? Inputs.SetFocus(Session.Context()) : Inputs.LoseWindowFocus();
        if (!changed)
        {
            return changed;
        }
        Focused = receivesInput;
        auto policy = Session.Queue().CurrentPolicy();
        policy.Focused = Focused;
        Session.Queue().Update(policy);
    }
    return {};
}

Status MobileInputSession::Submit(input::Event event)
{
    return Active && Focused ? Inputs.Submit(std::move(event), Session.Context()) : Status{};
}

bool MobileInputSession::TakeClockReset() noexcept { return std::exchange(ClockReset, false); }

bool MobileInputSession::ProcessRequests()
{
    auto& queue = Session.Queue();
    for (const auto& pending : queue.TakeReady())
    {
        if (std::holds_alternative<ExitGame>(pending.Command) && queue.CanExecute(pending))
        {
            queue.Finish(pending.Id, RequestState::kSucceeded, {});
            return false;
        }
    }
    return true;
}

Result<bool> MobileInputSession::Advance(GameEntry& entry, double deltaSeconds)
{
    if (!Active || !ProcessRequests())
    {
        return false;
    }
    if (Suspended)
    {
        return true;
    }
    const auto advanced = entry.AdvanceInput(deltaSeconds, System(), Game().Context(), Game().Requests());
    if (!advanced)
    {
        return advanced;
    }
    return ProcessRequests() && *advanced;
}

void MobileInputSession::BeginStop()
{
    Session.BeginStop();
    if (Focused)
    {
        // 清空焦点无需查找目标上下文。
        [[maybe_unused]] const auto unfocused = Inputs.LoseWindowFocus();
    }
    Active = false;
    Suspended = true;
    Focused = false;
    ClockReset = false;
}

void MobileInputSession::FinishStop()
{
    BeginStop();
    Session.FinishStop();
}
} // namespace pg::app::detail
