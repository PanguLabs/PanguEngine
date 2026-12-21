#include "InputSystem.h"
#include "Error.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputMapping.h"
#include "InputState.h"

#include "Content/MappingCodec.h"
#include "Result.h"

#include <algorithm>
#include <cmath>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace pg::input
{
void detail::SortActive(std::vector<ActiveMapping>& active)
{
    std::ranges::sort(active, [](const auto& left, const auto& right)
                      { return std::pair{left.Priority, left.Order} > std::pair{right.Priority, right.Order}; });
}

std::unexpected<Error> InputSystem::Impl::Fail(std::string message)
{
    constexpr auto kInputDomain = ErrorDomainId::Constant<0x70672e696e707574ULL>();
    Diagnostic = std::move(message);
    return std::unexpected(Error{kInputDomain, 1});
}

InputSystem::InputSystem()
    : State(std::make_unique<Impl>())
{
}
InputSystem::~InputSystem() = default;

const std::string& InputSystem::LastDiagnostic() const noexcept { return State->Diagnostic; }

Result<ContextId> InputSystem::CreateContext(std::span<const MappingContext> mappings,
                                             std::span<const MappingActivation> initial)
{
    detail::ContextState context;
    for (const auto& mapping : mappings)
    {
        if (const auto valid = content::Validate(mapping); !valid)
        {
            return State->Fail(valid.error().FieldPath + ": " + valid.error().Reason);
        }
        if (!context.Mappings.emplace(mapping.Id, mapping).second)
        {
            return State->Fail("映射 ID 重复");
        }
        for (const auto& binding : mapping.Bindings)
        {
            const auto [entry, inserted] = context.Actions.try_emplace(binding.Action.Key);
            auto& action = entry->second;
            if (!inserted && (action.Type != binding.Action.Type || action.Mode != binding.Action.Mode))
            {
                return State->Fail("跨映射的动作类型或行为冲突：" + binding.Action.Key);
            }
            action.Type = binding.Action.Type;
            action.Mode = binding.Action.Mode;
        }
    }
    for (const auto& activation : initial)
    {
        if (!context.Mappings.contains(activation.Id) ||
            std::ranges::contains(context.Active, activation.Id, &detail::ActiveMapping::Id))
        {
            return State->Fail("初始激活项未登记或重复");
        }
        context.Active.push_back(
            {.Id = activation.Id, .Priority = activation.Priority, .Order = context.Active.size()});
    }
    detail::SortActive(context.Active);
    context.Routes = detail::BuildRoutes(context, context.Active);
    if (State->NextContext == 0)
    {
        return State->Fail("上下文编号已用尽");
    }
    const auto id = State->NextContext++;
    State->Contexts.emplace(id, std::move(context));
    return id;
}

Status InputSystem::DestroyContext(ContextId id)
{
    const auto found = State->Contexts.find(id);
    if (found == State->Contexts.end() || found->second.Borrowed)
    {
        return State->Fail("上下文不存在或其模拟步仍在借用");
    }
    State->EraseContext(id);
    return {};
}

void InputSystem::Impl::EraseContext(ContextId id)
{
    if (Focus == id)
    {
        Focus.reset();
    }
    for (auto& [source, control] : Physical)
    {
        if (control.Receiver == id)
        {
            control.Receiver.reset();
        }
    }
    Contexts.erase(id);
}

void InputSystem::Impl::RouteControl(const Event& event, const detail::ControlSample& sample,
                                     std::optional<ContextId>& receiver)
{
    const detail::PhysicalSource source{.Device = event.DeviceId, .Control = sample.Control};
    if (!std::holds_alternative<MouseAxis>(sample.Control))
    {
        const auto previous = Physical.find(source);
        // 窗口恢复后可能先收到孤立的自动重复，不能据此为控件重新指定按下者。
        if (const auto* key = std::get_if<KeyEvent>(&event.Payload);
            previous == Physical.end() && key != nullptr && key->Down && key->Repeat)
        {
            return;
        }
        const bool released = sample.Value == Axis2{};
        const bool button = std::holds_alternative<PhysicalKey>(sample.Control) ||
                            std::holds_alternative<MouseButton>(sample.Control) ||
                            std::holds_alternative<GamepadButton>(sample.Control);
        const auto owner = previous == Physical.end() ? receiver : previous->second.Receiver;
        const bool heldOnConnect = button && previous != Physical.end() && previous->second.HeldOnConnect;
        if (owner && owner != Focus)
        {
            // 跨窗口的配对释放只清理原接收者，不为它伪造原始事件。
            detail::Evaluate(Contexts.at(*owner), event.DeviceId, sample, true);
        }
        if (released)
        {
            Physical.erase(source);
        }
        else
        {
            Physical.insert_or_assign(source, detail::PhysicalControlState{
                                                  .Value = sample.Value,
                                                  .Receiver = button ? owner : receiver,
                                                  .HeldOnConnect = heldOnConnect,
                                              });
        }
        if (button && !heldOnConnect && owner != receiver)
        {
            receiver.reset();
        }
    }
    const auto* key = std::get_if<KeyEvent>(&event.Payload);
    const bool suppressPress = key != nullptr && key->Down && (key->Repeat || key->ConsumedByIme);
    if (receiver && !suppressPress)
    {
        detail::Evaluate(Contexts.at(*receiver), event.DeviceId, sample);
    }
    else if (!receiver && Focus && !Contexts.at(*Focus).Suspended)
    {
        // 当前上下文可能正在等待由别的窗口接收的物理释放或回中。
        detail::Evaluate(Contexts.at(*Focus), event.DeviceId, sample, true);
    }
}

Status InputSystem::Submit(Event event, std::optional<ContextId> receiver)
{
    if (receiver && !State->Contexts.contains(*receiver))
    {
        return State->Fail("事件接收上下文不存在");
    }
    if (receiver != State->Focus || (receiver && State->Contexts.at(*receiver).Suspended))
    {
        receiver.reset();
    }
    const auto sample = detail::ReadControl(event.Payload);
    if (sample && (!std::isfinite(sample->Value.X) || !std::isfinite(sample->Value.Y)))
    {
        return State->Fail("控件采样包含非有限值");
    }
    if (State->NextSequence == 0)
    {
        return State->Fail("事件序列号已用尽");
    }
    if (const auto* connected = std::get_if<DeviceConnectedEvent>(&event.Payload))
    {
        if (const auto status = State->ConnectDevice(event.DeviceId, connected->Sample); !status)
        {
            return status;
        }
    }
    else if (std::holds_alternative<DeviceDisconnectedEvent>(event.Payload))
    {
        State->ClearDevice(event.DeviceId);
        State->Disconnected.insert(event.DeviceId);
    }
    else if (State->Disconnected.contains(event.DeviceId) ||
             (event.SynthesizedFromTouch && (std::holds_alternative<MouseButtonEvent>(event.Payload) ||
                                             std::holds_alternative<MouseMotionEvent>(event.Payload) ||
                                             std::holds_alternative<MouseWheelEvent>(event.Payload) ||
                                             std::holds_alternative<MousePositionEvent>(event.Payload))))
    {
        receiver.reset();
    }
    else if (const auto* touch = std::get_if<TouchEvent>(&event.Payload))
    {
        State->RouteTouch(event.DeviceId, *touch, receiver);
    }
    else if (sample)
    {
        State->RouteControl(event, *sample, receiver);
    }
    event.Sequence = State->NextSequence++;
    if (receiver)
    {
        State->Contexts.at(*receiver).Pending.Raw.push_back(std::move(event));
    }
    return {};
}
} // namespace pg::input
