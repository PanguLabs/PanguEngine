#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputMapping.h"
#include "InputState.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace pg::input::detail
{
namespace
{
// 平台验证前的统一初始值。映射可分别覆盖摇杆和扳机的死区。
constexpr float kStickDeadZone = 0.15F;
constexpr float kTriggerDeadZone = 0.05F;

Axis2 Digital(bool down) { return {.X = down ? 1.F : 0.F, .Y = 0.F}; }

Axis2 Convert(const Binding& binding, Axis2 input, bool held)
{
    auto value = ApplyDeadZone(binding, input);
    if (binding.InputComponent)
    {
        value = {.X = *binding.InputComponent == Component::kX ? value.X : value.Y, .Y = 0.F};
    }
    if (binding.Convert == Conversion::kAxisToDigital)
    {
        // 映射已通过结构校验，此转换要求同时提供两个阈值。
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access)
        return Digital(held ? value.X > *binding.Release : value.X >= *binding.Press);
    }
    if (binding.OutputComponent == Component::kY)
    {
        value = {.X = 0.F, .Y = value.X};
    }
    return value;
}

struct EventAction
{
    std::string_view Key;
    ActionState* Action{};
    DeltaSum Delta{};
};

void ApplyBinding(const MappingContext& mapping, std::size_t index, DeviceId device, Axis2 input, EventAction& affected)
{
    auto& action = *affected.Action;
    const auto& binding = mapping.Bindings.at(index);
    const BindingSource source{.Mapping = mapping.Id, .BindingIndex = index, .Device = device};
    const auto converted = Convert(binding, input, action.Contributions.contains(source));
    const float scale = binding.Scale.value_or(1.F);
    if (action.Mode == Behavior::kDelta)
    {
        affected.Delta.X += static_cast<double>(converted.X) * scale;
        affected.Delta.Y += static_cast<double>(converted.Y) * scale;
        return;
    }
    const Axis2 value{.X = converted.X * scale, .Y = converted.Y * scale};
    if (value == Axis2{})
    {
        action.Contributions.erase(source);
    }
    else
    {
        action.Contributions.insert_or_assign(source, value);
    }
}

void Publish(ContextState& context, const EventAction& affected)
{
    auto& action = *affected.Action;
    if (action.Mode == Behavior::kState)
    {
        PublishState(context, affected.Key, action);
        return;
    }

    if (affected.Delta.X == 0. && affected.Delta.Y == 0.)
    {
        return;
    }
    action.PendingDelta.X += affected.Delta.X;
    action.PendingDelta.Y += affected.Delta.Y;
    context.Pending.Changes.push_back({
        .Key = affected.Key,
        .Kind = ChangeKind::kValueChanged,
        .Value = TypedValue(action.Type, affected.Delta.ToAxis2()),
        .Reason = std::nullopt,
    });
}
} // namespace

Axis2 ApplyDeadZone(const Binding& binding, Axis2 value)
{
    if (std::holds_alternative<GamepadTrigger>(binding.Control))
    {
        const float deadZone = binding.DeadZone.value_or(kTriggerDeadZone);
        return {.X = std::clamp((value.X - deadZone) / (1.F - deadZone), 0.F, 1.F), .Y = 0.F};
    }
    if (std::holds_alternative<GamepadStick>(binding.Control))
    {
        const float deadZone = binding.DeadZone.value_or(kStickDeadZone);
        const float radius = std::hypot(value.X, value.Y);
        if (radius <= deadZone)
        {
            return {};
        }
        const float magnitude = (std::min(radius, 1.F) - deadZone) / (1.F - deadZone);
        return {.X = (value.X / radius) * magnitude, .Y = (value.Y / radius) * magnitude};
    }
    return value;
}

ChangeValue TypedValue(ValueKind type, Axis2 value)
{
    switch (type)
    {
    case ValueKind::kBool:
        return value.X != 0.F;
    case ValueKind::kFloat:
        return value.X;
    case ValueKind::kAxis2:
        return value;
    }
    std::unreachable();
}

Axis2 Aggregate(const ActionState& action, std::span<const BindingSource> excluded)
{
    if (action.Type == ValueKind::kBool && excluded.empty())
    {
        return Digital(!action.Contributions.empty());
    }
    double x{};
    double y{};
    for (const auto& [source, value] : action.Contributions)
    {
        if (std::ranges::contains(excluded, source))
        {
            continue;
        }
        if (action.Type == ValueKind::kBool)
        {
            return Digital(true);
        }
        x += value.X;
        y += value.Y;
    }
    return {.X = static_cast<float>(std::clamp(x, -1., 1.)), .Y = static_cast<float>(std::clamp(y, -1., 1.))};
}

namespace
{
std::optional<Change> UpdateState(std::string_view key, ValueKind type, Axis2& previous, Axis2 value,
                                  std::optional<CancelReason> reason)
{
    if (previous == value)
    {
        return {};
    }
    previous = value;
    auto kind = ChangeKind::kValueChanged;
    if (reason && value == Axis2{})
    {
        kind = ChangeKind::kCanceled;
    }
    else if (!reason && type == ValueKind::kBool)
    {
        kind = value.X != 0.F ? ChangeKind::kPressed : ChangeKind::kReleased;
    }
    return Change{
        .Key = key,
        .Kind = kind,
        .Value = TypedValue(type, value),
        .Reason = kind == ChangeKind::kCanceled ? reason : std::nullopt,
    };
}
} // namespace

void PublishState(ContextState& context, std::string_view key, ActionState& action, std::optional<CancelReason> reason,
                  std::optional<CancelReason> reasonWithoutTouch)
{
    if (context.UndeliveredTouch)
    {
        auto& pending = *context.UndeliveredTouch;
        const auto tracked = pending.ValuesWithoutTouch.find(key);
        if (tracked != pending.ValuesWithoutTouch.end())
        {
            // 在原路由求值处同时合成去掉首指后的值，保留其他来源被首指遮住的变化。
            const auto value = Aggregate(action, pending.Sources);
            if (const auto change = UpdateState(key, action.Type, tracked->second, value,
                                                reasonWithoutTouch ? reasonWithoutTouch : reason))
            {
                pending.ChangesWithoutTouch.push_back({.Position = context.Pending.Changes.size(), .Entry = *change});
            }
        }
    }
    if (const auto change = UpdateState(key, action.Type, action.Value, Aggregate(action), reason))
    {
        context.Pending.Changes.push_back(*change);
    }
}

std::optional<ControlSample> ReadControl(const EventPayload& payload)
{
    return std::visit(
        []<class T>(const T& event) -> std::optional<ControlSample>
        {
            if constexpr (std::is_same_v<T, KeyEvent>)
            {
                return ControlSample{event.Physical, Digital(event.Down)};
            }
            else if constexpr (std::is_same_v<T, MouseButtonEvent> || std::is_same_v<T, GamepadButtonEvent>)
            {
                return ControlSample{event.Button, Digital(event.Down)};
            }
            else if constexpr (std::is_same_v<T, GamepadStickEvent>)
            {
                return ControlSample{event.Stick, event.Value};
            }
            else if constexpr (std::is_same_v<T, GamepadTriggerEvent>)
            {
                return ControlSample{event.Trigger, {event.Value, 0.F}};
            }
            else if constexpr (std::is_same_v<T, MouseMotionEvent>)
            {
                return ControlSample{MouseAxis::kMotion, event.Delta};
            }
            else if constexpr (std::is_same_v<T, MouseWheelEvent>)
            {
                return ControlSample{MouseAxis::kWheel, event.Delta};
            }
            else
            {
                return std::nullopt;
            }
        },
        payload);
}

void Evaluate(ContextState& context, DeviceId device, const ControlSample& sample, bool neutralOnly)
{
    const auto routes = context.Routes.find(sample.Control);
    if (routes == context.Routes.end())
    {
        return;
    }
    std::vector<EventAction> affected;
    for (const auto& slot : routes->second)
    {
        const auto& mapping = context.Mappings.at(slot.Mapping);
        const auto& binding = mapping.Bindings.at(slot.Index);
        if (neutralOnly && ApplyDeadZone(binding, sample.Value) != Axis2{})
        {
            continue;
        }
        const BindingSource source{.Mapping = slot.Mapping, .BindingIndex = slot.Index, .Device = device};
        const auto gate = context.AwaitNeutral.find(source);
        if (gate != context.AwaitNeutral.end())
        {
            if (ApplyDeadZone(binding, sample.Value) == Axis2{})
            {
                context.AwaitNeutral.erase(gate);
            }
            continue;
        }
        auto entry = std::ranges::find(affected, binding.Action.Key, &EventAction::Key);
        if (entry == affected.end())
        {
            auto& action = context.Actions.at(binding.Action.Key);
            affected.push_back({.Key = binding.Action.Key, .Action = &action});
            entry = std::prev(affected.end());
        }
        ApplyBinding(mapping, slot.Index, device, sample.Value, *entry);
    }
    // 同一样本的所有绑定都写入后，才按动作首次参与顺序发布合成结果。
    for (const auto& entry : affected)
    {
        Publish(context, entry);
    }
}
} // namespace pg::input::detail
