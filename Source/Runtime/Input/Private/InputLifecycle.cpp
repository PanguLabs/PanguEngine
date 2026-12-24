#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputState.h"
#include "InputSystem.h"
#include "Result.h"

#include <cmath>
#include <optional>
#include <set>
#include <string_view>
#include <type_traits>
#include <variant>

namespace pg::input
{
namespace
{
template <class Predicate>
void Withdraw(detail::ContextState& context, CancelReason reason, const Predicate& affected)
{
    for (auto& [key, action] : context.Actions)
    {
        if (std::erase_if(action.Contributions, [&](const auto& entry) { return affected(entry.first); }) != 0)
        {
            detail::PublishState(context, key, action, reason);
        }
    }
}

bool HasValue(const ChangeValue& value)
{
    return std::visit([](const auto& item) { return item != std::remove_cvref_t<decltype(item)>{}; }, value);
}

void Suspend(detail::ContextState& context)
{
    context.UndeliveredTouch.reset();
    context.Primary.reset();
    context.Contacts.clear();
    Withdraw(context, CancelReason::kSessionSuspended, [](const auto&) { return true; });
    std::set<std::string_view> awaitingEnd;
    for (auto& [key, action] : context.Actions)
    {
        action.PendingDelta = {};
        const auto previous = context.Snapshot.Actions.find(key);
        if (action.Mode == Behavior::kState && previous != context.Snapshot.Actions.end() &&
            HasValue(previous->second.Value))
        {
            awaitingEnd.insert(key);
        }
    }
    // 结束同一段已交付状态的首个归零保留原序和原因；后续重新激活属于待丢弃输入。
    std::erase_if(context.Pending.Changes,
                  [&](const Change& change) { return HasValue(change.Value) || awaitingEnd.erase(change.Key) == 0; });
    context.Pending.Raw.clear();
    context.AwaitNeutral.clear();
}
} // namespace

void detail::GateControl(ContextState& context, const PhysicalSource& source, Axis2 value)
{
    const auto routes = context.Routes.find(source.Control);
    if (routes == context.Routes.end())
    {
        return;
    }
    for (const auto& slot : routes->second)
    {
        const auto& binding = context.Mappings.at(slot.Mapping).Bindings.at(slot.Index);
        if (ApplyDeadZone(binding, value) != Axis2{})
        {
            context.AwaitNeutral.insert({.Mapping = slot.Mapping, .BindingIndex = slot.Index, .Device = source.Device});
        }
    }
}

void InputSystem::Impl::RefreshGates(detail::ContextState& context) const
{
    context.AwaitNeutral.clear();
    for (const auto& [source, control] : Physical)
    {
        detail::GateControl(context, source, control.Value);
    }
}

void InputSystem::Impl::ClearDevice(DeviceId device)
{
    for (auto& [id, context] : Contexts)
    {
        std::erase_if(context.Contacts, [device](const auto& contact) { return contact.Device == device; });
        if (context.Primary && context.Primary->Device == device)
        {
            context.Primary.reset();
            context.UndeliveredTouch.reset();
        }
        const auto belongs = [device](const detail::BindingSource& source) { return source.Device == device; };
        Withdraw(context, CancelReason::kDeviceDisconnected, belongs);
        std::erase_if(context.AwaitNeutral, belongs);
    }
    std::erase_if(Physical, [device](const auto& entry) { return entry.first.Device == device; });
}

Status InputSystem::Impl::ConnectDevice(DeviceId device, const DeviceSample& snapshot)
{
    detail::PhysicalState initial;
    for (const auto& control : snapshot.Controls)
    {
        const auto sample = std::visit([](const auto& item) { return detail::ReadControl(item); }, control);
        if (!sample)
        {
            continue;
        }
        if (!std::isfinite(sample->Value.X) || !std::isfinite(sample->Value.Y))
        {
            return Fail("设备初始采样包含非有限值");
        }
        const detail::PhysicalSource source{.Device = device, .Control = sample->Control};
        if (sample->Value == Axis2{})
        {
            initial.erase(source);
        }
        else
        {
            initial.insert_or_assign(
                source, detail::PhysicalControlState{.Value = sample->Value, .Receiver = {}, .HeldOnConnect = true});
        }
    }
    // 先校验完整起始状态，再替换同编号上一连接的贡献、回中门槛与共享状态。
    ClearDevice(device);
    Disconnected.erase(device);
    if (Focus)
    {
        for (const auto& [source, control] : initial)
        {
            detail::GateControl(Contexts.at(*Focus), source, control.Value);
        }
    }
    Physical.merge(initial);
    return {};
}

Status InputSystem::SetFocus(std::optional<ContextId> owner)
{
    if (owner && !State->Contexts.contains(*owner))
    {
        return State->Fail("焦点上下文不存在");
    }
    if (owner != State->Focus)
    {
        if (State->Focus)
        {
            auto& old = State->Contexts.at(*State->Focus);
            // 失焦结算此前的触摸变化，重新取得焦点后也不回溯这段输入。
            old.UndeliveredTouch.reset();
            Withdraw(old, CancelReason::kFocusLost, [](const auto&) { return true; });
        }
        State->Focus = owner;
        if (owner)
        {
            State->RefreshGates(State->Contexts.at(*owner));
        }
    }
    return {};
}

Status InputSystem::LoseWindowFocus()
{
    if (auto status = SetFocus(std::nullopt); !status)
    {
        return status;
    }
    // 逻辑焦点可能已切换，原生触点仍归先前的上下文。
    for (auto& [id, context] : State->Contexts)
    {
        context.Primary.reset();
        context.Contacts.clear();
    }
    // 键鼠由窗口消息驱动，下一次非重复按下是新的边沿。持续轮询的手柄仍须回中。
    std::erase_if(State->Physical,
                  [](const auto& entry)
                  {
                      return !entry.second.HeldOnConnect && (std::holds_alternative<PhysicalKey>(entry.first.Control) ||
                                                             std::holds_alternative<MouseButton>(entry.first.Control));
                  });
    return {};
}

Status InputSystem::SetSuspended(ContextId id, bool suspended)
{
    const auto found = State->Contexts.find(id);
    if (found == State->Contexts.end())
    {
        return State->Fail("暂停上下文不存在");
    }
    auto& context = found->second;
    if (context.Suspended != suspended)
    {
        context.Suspended = suspended;
        if (suspended)
        {
            Suspend(context);
        }
        else if (State->Focus == id)
        {
            State->RefreshGates(context);
        }
    }
    return {};
}

Status InputSystem::LoseCapture(ContextId id)
{
    const auto found = State->Contexts.find(id);
    if (found == State->Contexts.end())
    {
        return State->Fail("鼠标捕获上下文不存在");
    }
    auto& context = found->second;
    Withdraw(
        context, CancelReason::kCaptureLost, [&](const detail::BindingSource& source)
        { return context.Mappings.at(source.Mapping).Bindings.at(source.BindingIndex).Device == DeviceKind::kMouse; });
    for (const auto& [source, control] : State->Physical)
    {
        if (control.Receiver == id && std::holds_alternative<MouseButton>(source.Control))
        {
            detail::GateControl(context, source, control.Value);
        }
    }
    return {};
}
} // namespace pg::input
