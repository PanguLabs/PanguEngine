#include "InputContext.h"
#include "InputAction.h"
#include "InputEvent.h"
#include "InputMapping.h"
#include "InputState.h"
#include "InputSystem.h"
#include "Result.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <utility>

namespace pg::input
{
detail::EventBatch::EventBatch()
{
    constexpr std::size_t kInitialCapacity = 64;
    Raw.reserve(kInitialCapacity);
    Changes.reserve(kInitialCapacity);
}

std::span<const Event> StepView::RawEvents() const noexcept { return Snapshot->Events.Raw; }

std::span<const Change> StepView::Changes() const noexcept { return Snapshot->Events.Changes; }

bool StepView::IsMappingActive(MappingId id) const noexcept
{
    return std::ranges::contains(Snapshot->Active, id, &detail::ActiveMapping::Id);
}

std::span<const Change> StepView::ChangesFor(std::string_view key) const noexcept
{
    const auto found = Snapshot->Actions.find(key);
    if (found == Snapshot->Actions.end())
    {
        return {};
    }
    return found->second.Changes;
}

const ChangeValue* StepView::FindValue(std::string_view key) const noexcept
{
    const auto found = Snapshot->Actions.find(key);
    return found == Snapshot->Actions.end() ? nullptr : &found->second.Value;
}

bool StepView::Pressed(Action<bool, Behavior::kState> action) const noexcept
{
    return std::ranges::contains(Changes(action), ChangeKind::kPressed, &Change::Kind);
}

bool StepView::Released(Action<bool, Behavior::kState> action) const noexcept
{
    return std::ranges::contains(Changes(action), ChangeKind::kReleased, &Change::Kind);
}

std::size_t StepView::PressCount(Action<bool, Behavior::kState> action) const noexcept
{
    return static_cast<std::size_t>(std::ranges::count(Changes(action), ChangeKind::kPressed, &Change::Kind));
}

Result<StepView> InputSystem::BeginStep(ContextId id)
{
    const auto found = State->Contexts.find(id);
    if (found == State->Contexts.end() || found->second.Borrowed || found->second.Suspended)
    {
        return State->Fail("模拟步的上下文不存在、已暂停或已有借用");
    }
    auto& context = found->second;
    auto& snapshot = context.Snapshot;
    snapshot.Active = context.Active;
    // 单独冻结本步的输入和动作值，借用期间仍可为下一步接收事件。
    std::swap(context.Pending, snapshot.Events);
    context.UndeliveredTouch.reset();
    for (auto& [key, action] : context.Actions)
    {
        const auto value =
            action.Mode == Behavior::kDelta ? std::exchange(action.PendingDelta, {}).ToAxis2() : action.Value;
        snapshot.Actions[key].Value = detail::TypedValue(action.Type, value);
    }
    for (const auto& change : snapshot.Events.Changes)
    {
        snapshot.Actions.at(change.Key).Changes.push_back(change);
    }
    context.Borrowed = true;
    return StepView(snapshot);
}

Status InputSystem::EndStep(ContextId id)
{
    const auto found = State->Contexts.find(id);
    if (found == State->Contexts.end() || !found->second.Borrowed)
    {
        return State->Fail("上下文没有正在借用的模拟步");
    }
    auto& context = found->second;
    if (context.ClosingSession)
    {
        context.Borrowed = false;
        return DestroyContext(id);
    }
    context.Snapshot.Events.Raw.clear();
    context.Snapshot.Events.Changes.clear();
    for (auto& [key, action] : context.Snapshot.Actions)
    {
        action.Changes.clear();
    }
    context.Borrowed = false;
    detail::PublishMappings(context, State->Physical);
    return {};
}
} // namespace pg::input
