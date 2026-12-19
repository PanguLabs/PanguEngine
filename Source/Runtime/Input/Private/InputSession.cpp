#include "InputSession.h"

#include "ActionSetData.h"
#include "Content/MappingIdentity.h"
#include "HostOperation.h"
#include "InputContext.h"
#include "InputMapping.h"
#include "InputState.h"
#include "InputSystem.h"
#include "ModuleIdentity.h"
#include "RegistrationContext.h"
#include "Result.h"
#include "SessionAccess.h"

#include <EngineHost.h>
#include <HostError.h>
#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <set>
#include <span>
#include <utility>

namespace pg::input
{
InputSession::InputSession(std::unique_ptr<detail::SessionData> data) noexcept
    : Data(std::move(data))
{
}
InputSession::~InputSession() { Close(); }
InputSession::InputSession(InputSession&&) noexcept = default;
InputSession& InputSession::operator=(InputSession&& other) noexcept
{
    if (this != &other)
    {
        Close();
        Data = std::move(other.Data);
    }
    return *this;
}

ContextId InputSession::Context() const noexcept { return Data ? Data->Id : 0; }

void InputSession::Close() noexcept
{
    if (!Data)
    {
        return;
    }
    const auto& system = Data->System;
    const auto found = system.State->Contexts.find(Data->Id);
    if (found != system.State->Contexts.end())
    {
        if (found->second.Borrowed)
        {
            // EndStep 结束快照借用后再清理上下文及动作所有者。
            found->second.ClosingSession = std::move(Data);
            return;
        }
        system.State->EraseContext(Data->Id);
    }
    Data.reset();
}

Result<InputSession> detail::SessionAccess::Open(std::span<const module::RegisteredDeclaration> declarations,
                                                 const Acquire& acquire, InputSystem& system,
                                                 std::span<const MappingContext> mappings,
                                                 std::span<const MappingActivation> initial)
{
    auto state = std::make_unique<SessionData>(system);
    ActionRegistry actions;
    std::set<module::ModuleId> owners;
    for (const auto& declaration : declarations)
    {
        if (declaration.Kind != kActionSetKind)
        {
            continue;
        }
        if (!owners.insert(declaration.Owner).second)
        {
            return system.State->Fail("同一所有者登记了多个动作集合：" + OwnerText(declaration.Owner));
        }
        auto use = acquire(declaration.Owner);
        if (!use)
        {
            system.State->Diagnostic = "无法取得动作集合所有者的使用凭证：" + OwnerText(declaration.Owner);
            return std::unexpected(use.error());
        }
        state->Owners.push_back(std::move(*use));
        if (auto collected = CollectActions(actions, declaration); !collected)
        {
            return system.State->Fail(std::move(collected.error()));
        }
    }
    for (const auto& mapping : mappings)
    {
        for (std::size_t i = 0; i < mapping.Bindings.size(); ++i)
        {
            const auto& binding = mapping.Bindings.at(i);
            const auto action = actions.find(binding.Action.Key);
            if (action == actions.end())
            {
                return system.State->Fail(std::format("{} bindings[{}] 引用未声明的动作：{}",
                                                      content::FormatMappingId(mapping.Id), i, binding.Action.Key));
            }
            if (binding.Action.Type != action->second.Type || binding.Action.Mode != action->second.Mode)
            {
                return system.State->Fail(std::format("{} bindings[{}] 与动作声明的类型或行为不符：{}",
                                                      content::FormatMappingId(mapping.Id), i, binding.Action.Key));
            }
        }
    }
    // CreateContext 在发布上下文前完成结构、映射 ID 及完整初始列表的校验。
    auto context = system.CreateContext(mappings, initial);
    if (!context)
    {
        return std::unexpected(context.error());
    }
    state->Id = *context;
    return InputSession(std::move(state));
}

Result<InputSession> OpenSession(const engine::EngineHost& host, InputSystem& system,
                                 std::span<const MappingContext> mappings, std::span<const MappingActivation> initial)
{
    auto declarations = host.InspectDeclarations();
    if (!declarations)
    {
        return std::unexpected(declarations.error());
    }
    if (host.GetState() != engine::HostState::kReady)
    {
        return std::unexpected(engine::MakeHostError(engine::HostError::kInvalidState));
    }
    return detail::SessionAccess::Open(
        *declarations, [&](module::ModuleId id) { return host.AcquireModuleUse(id); }, system, mappings, initial);
}
} // namespace pg::input
