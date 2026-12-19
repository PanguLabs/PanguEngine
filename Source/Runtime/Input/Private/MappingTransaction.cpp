#include "InputAction.h"
#include "InputContext.h"
#include "InputMapping.h"
#include "InputState.h"
#include "InputSystem.h"
#include "Result.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::input
{
namespace
{
using detail::ActiveMapping;
using detail::BindingRoutes;
using detail::BindingSlot;
using detail::ContextState;

std::optional<std::string_view> ApplyRequest(const ContextState& context, std::vector<ActiveMapping>& active,
                                             const MappingRequest& request)
{
    const auto id = std::visit([](const auto& operation) { return operation.Id; }, request);
    if (!context.Mappings.contains(id))
    {
        return "映射请求引用了未登记的 ID";
    }
    const auto found = std::ranges::find(active, id, &ActiveMapping::Id);
    if (std::holds_alternative<DeactivateMapping>(request))
    {
        if (found != active.end())
        {
            active.erase(found);
        }
        return {};
    }
    if (const auto* priority = std::get_if<SetMappingPriority>(&request))
    {
        if (found == active.end())
        {
            return "无法调整未激活映射的优先级";
        }
        found->Priority = priority->Priority;
        return {};
    }

    const auto activation = std::get<ActivateMapping>(request);
    if (found != active.end())
    {
        found->Priority = activation.Priority;
        return {};
    }
    const auto newest = std::ranges::max_element(active, {}, &ActiveMapping::Order);
    const auto order = newest == active.end() ? 0U : newest->Order + 1;
    active.push_back({.Id = id, .Priority = activation.Priority, .Order = order});
    return {};
}

bool HasRoute(const BindingRoutes& routes, const BindingControl& control, BindingSlot slot)
{
    const auto found = routes.find(control);
    return found != routes.end() && std::ranges::contains(found->second, slot);
}

void WithdrawContributions(ContextState& context, const BindingRoutes& routes, std::span<const ActiveMapping> active)
{
    // Actions 的拥有型字符串按 UTF-8 字节排序，与动作登记及绑定顺序无关。
    for (auto& [key, action] : context.Actions)
    {
        auto reason = CancelReason::kMappingBlocked;
        auto reasonWithoutTouch = CancelReason::kMappingBlocked;
        const auto removed = std::erase_if(
            action.Contributions,
            [&](const auto& contribution)
            {
                const auto& source = contribution.first;
                const auto& binding = context.Mappings.at(source.Mapping).Bindings.at(source.BindingIndex);
                if (HasRoute(routes, binding.Control, {.Mapping = source.Mapping, .Index = source.BindingIndex}))
                {
                    return false;
                }
                if (!std::ranges::contains(active, source.Mapping, &ActiveMapping::Id))
                {
                    // 同一动作同时失去已停用和被覆盖来源时，优先报告显式停用。
                    reason = CancelReason::kMappingDeactivated;
                    if (!context.UndeliveredTouch || !std::ranges::contains(context.UndeliveredTouch->Sources, source))
                    {
                        reasonWithoutTouch = reason;
                    }
                }
                return true;
            });
        if (removed != 0)
        {
            detail::PublishState(context, key, action, reason, reasonWithoutTouch);
        }
    }
}

void UpdateNeutralGates(ContextState& context, const BindingRoutes& routes, const detail::PhysicalState& physical)
{
    std::erase_if(context.AwaitNeutral,
                  [&](const detail::BindingSource& source)
                  {
                      const auto& binding = context.Mappings.at(source.Mapping).Bindings.at(source.BindingIndex);
                      return !HasRoute(routes, binding.Control,
                                       {.Mapping = source.Mapping, .Index = source.BindingIndex});
                  });
    for (const auto& [source, value] : physical)
    {
        const auto found = routes.find(source.Control);
        if (found == routes.end())
        {
            continue;
        }
        for (const auto& slot : found->second)
        {
            const auto& binding = context.Mappings.at(slot.Mapping).Bindings.at(slot.Index);
            if (!HasRoute(context.Routes, source.Control, slot) &&
                detail::ApplyDeadZone(binding, value.Value) != Axis2{})
            {
                context.AwaitNeutral.insert(
                    {.Mapping = slot.Mapping, .BindingIndex = slot.Index, .Device = source.Device});
            }
        }
    }
}
} // namespace

detail::BindingRoutes detail::BuildRoutes(const ContextState& context, std::span<const ActiveMapping> active)
{
    BindingRoutes routes;
    std::set<BindingControl> consumed;
    for (const auto& layer : active)
    {
        const auto& mapping = context.Mappings.at(layer.Id);
        for (std::size_t i = 0; i < mapping.Bindings.size(); ++i)
        {
            const auto& control = mapping.Bindings.at(i).Control;
            if (!consumed.contains(control))
            {
                routes[control].push_back({.Mapping = layer.Id, .Index = i});
            }
        }
        if (mapping.Block)
        {
            break;
        }
        // 同层的所有分量均可求值，消费只影响后续层。
        for (const auto& binding : mapping.Bindings)
        {
            if (binding.Consume)
            {
                consumed.insert(binding.Control);
            }
        }
    }
    return routes;
}

Status InputSystem::QueueMappings(ContextId id, std::span<const MappingRequest> batch)
{
    const auto found = State->Contexts.find(id);
    if (found == State->Contexts.end())
    {
        return State->Fail("映射请求的上下文不存在");
    }
    auto& context = found->second;
    const auto& previous = context.PendingMappings.empty() ? context.Active : context.PendingMappings.back();
    auto active = previous;
    for (const auto& request : batch)
    {
        if (const auto error = ApplyRequest(context, active, request))
        {
            return State->Fail(std::string(*error));
        }
    }
    detail::SortActive(active);
    if (active != previous)
    {
        context.PendingMappings.push_back(std::move(active));
    }
    return {};
}

void detail::PublishMappings(ContextState& context, const PhysicalState& physical)
{
    for (auto& active : context.PendingMappings)
    {
        auto routes = BuildRoutes(context, active);
        WithdrawContributions(context, routes, active);
        UpdateNeutralGates(context, routes, physical);
        context.Routes = std::move(routes);
        context.Active = std::move(active);
    }
    context.PendingMappings.clear();
}
} // namespace pg::input
