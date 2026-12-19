#include "InputContext.h"
#include "InputEvent.h"
#include "InputMapping.h"
#include "InputState.h"
#include "InputSystem.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace pg::input
{
namespace
{
void StartPrimary(detail::ContextState& context, detail::ContactId contact)
{
    context.Primary = contact;
    const auto routes = context.Routes.find(TouchControl::kPrimary);
    if (routes == context.Routes.end())
    {
        return;
    }
    auto& pending = context.UndeliveredTouch.emplace();
    pending.FirstChange = context.Pending.Changes.size();
    for (const auto& slot : routes->second)
    {
        const auto& binding = context.Mappings.at(slot.Mapping).Bindings.at(slot.Index);
        const auto& key = binding.Action.Key;
        pending.ValuesWithoutTouch.try_emplace(key, context.Actions.at(key).Value);
        pending.Sources.push_back({.Mapping = slot.Mapping, .BindingIndex = slot.Index, .Device = contact.Device});
    }
    detail::Evaluate(context, contact.Device, {.Control = TouchControl::kPrimary, .Value = {.X = 1.F}});
}

void RetractPending(detail::ContextState& context, const detail::PendingTouch& pending)
{
    const auto& original = context.Pending.Changes;
    std::vector<Change> corrected(original.begin(),
                                  original.begin() + static_cast<std::ptrdiff_t>(pending.FirstChange));
    auto next = pending.ChangesWithoutTouch.begin();
    for (std::size_t position = pending.FirstChange; position < original.size(); ++position)
    {
        while (next != pending.ChangesWithoutTouch.end() && next->Position == position)
        {
            corrected.push_back(next->Entry);
            ++next;
        }
        if (!pending.ValuesWithoutTouch.contains(original.at(position).Key))
        {
            corrected.push_back(original.at(position));
        }
    }
    for (; next != pending.ChangesWithoutTouch.end(); ++next)
    {
        corrected.push_back(next->Entry);
    }
    context.Pending.Changes = std::move(corrected);
    for (const auto& [key, value] : pending.ValuesWithoutTouch)
    {
        auto& action = context.Actions.find(key)->second;
        for (const auto& source : pending.Sources)
        {
            action.Contributions.erase(source);
        }
        action.Value = value;
    }
}

void CancelPrimary(detail::ContextState& context, DeviceId device)
{
    if (context.UndeliveredTouch)
    {
        RetractPending(context, *context.UndeliveredTouch);
        context.UndeliveredTouch.reset();
        return;
    }
    for (auto& [key, action] : context.Actions)
    {
        const auto removed =
            std::erase_if(action.Contributions,
                          [&](const auto& entry)
                          {
                              const auto& source = entry.first;
                              return source.Device == device &&
                                     std::holds_alternative<TouchControl>(
                                         context.Mappings.at(source.Mapping).Bindings.at(source.BindingIndex).Control);
                          });
        if (removed != 0)
        {
            detail::PublishState(context, key, action, CancelReason::kSystemCanceled);
        }
    }
}
} // namespace

void InputSystem::Impl::RouteTouch(DeviceId device, const TouchEvent& touch, std::optional<ContextId>& receiver)
{
    const detail::ContactId contact{.Device = device, .Contact = touch.Contact};
    const auto owner =
        std::ranges::find_if(Contexts, [&](const auto& entry) { return entry.second.Contacts.contains(contact); });
    if (owner == Contexts.end())
    {
        if (!receiver || touch.Phase != TouchPhase::kStart)
        {
            receiver.reset();
            return;
        }
        auto& context = Contexts.at(*receiver);
        context.Contacts.insert(contact);
        if (context.Contacts.size() == 1)
        {
            StartPrimary(context, contact);
        }
        return;
    }
    if (receiver != owner->first)
    {
        receiver.reset();
    }
    if (touch.Phase != TouchPhase::kEnd && touch.Phase != TouchPhase::kCancel)
    {
        return;
    }
    auto& context = owner->second;
    context.Contacts.erase(contact);
    if (context.Primary != contact)
    {
        return;
    }
    context.Primary.reset();
    if (touch.Phase == TouchPhase::kCancel)
    {
        CancelPrimary(context, device);
    }
    else
    {
        context.UndeliveredTouch.reset();
        detail::Evaluate(context, device, {.Control = TouchControl::kPrimary, .Value = {}});
    }
}
} // namespace pg::input
