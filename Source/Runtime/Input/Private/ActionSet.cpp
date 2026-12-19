#include "ActionSet.h"
#include "ActionSetData.h"
#include "InputAction.h"
#include "ModuleDeclaration.h"
#include "ModuleIdentity.h"
#include "RegistrationContext.h"
#include "Result.h"

#include <cstddef>
#include <cstring>
#include <expected>
#include <span>
#include <utility>
#include <vector>

namespace pg::input
{
Status DeclareActionSet(module::RegistrationContext& registration, module::DeclarationId id,
                        std::span<const ActionDefinition> actions)
{
    // 进程内的注册记录采用长度前缀，保留键的所有字节；不进入跨平台 Recipe。
    std::vector<std::byte> bytes;
    for (const auto& action : actions)
    {
        bytes.push_back(static_cast<std::byte>(action.Type));
        bytes.push_back(static_cast<std::byte>(action.Mode));
        const auto length = action.Key.size();
        bytes.append_range(std::as_bytes(std::span{&length, 1U}));
        bytes.append_range(std::as_bytes(std::span{action.Key}));
    }
    return registration.DeclareData(id, detail::kActionSetKind, bytes, "Input.ActionSet");
}

std::string detail::OwnerText(module::ModuleId owner)
{
    const auto digits = module::FormatModuleId(owner);
    return {digits.begin(), digits.end()};
}

std::expected<void, std::string> detail::CollectActions(ActionRegistry& registry,
                                                        const module::RegisteredDeclaration& declaration)
{
    auto bytes = std::span{declaration.Data};
    while (!bytes.empty())
    {
        constexpr auto kHeaderSize = 2U + sizeof(std::size_t);
        if (bytes.size() < kHeaderSize)
        {
            return std::unexpected("动作集合记录不完整：" + OwnerText(declaration.Owner));
        }
        const auto type = static_cast<ValueKind>(bytes.front());
        const auto mode = static_cast<Behavior>(bytes.subspan(1).front());
        std::size_t length{};
        std::memcpy(&length, bytes.subspan(2).data(), sizeof(length));
        bytes = bytes.subspan(kHeaderSize);
        if (length == 0 || length > bytes.size())
        {
            return std::unexpected("动作键长度无效：" + OwnerText(declaration.Owner));
        }
        std::string key(length, '\0');
        std::memcpy(key.data(), bytes.data(), length);
        bytes = bytes.subspan(length);
        if ((type != ValueKind::kBool && type != ValueKind::kFloat && type != ValueKind::kAxis2) ||
            (mode != Behavior::kState && mode != Behavior::kDelta) ||
            (type == ValueKind::kBool && mode == Behavior::kDelta))
        {
            return std::unexpected("动作类型或行为无效：" + key + "，所有者 " + OwnerText(declaration.Owner));
        }
        const auto [existing, inserted] = registry.try_emplace(std::move(key), declaration.Owner, type, mode);
        if (!inserted)
        {
            return std::unexpected("动作键重复：" + existing->first + "，所有者 " + OwnerText(existing->second.Owner) +
                                   " 和 " + OwnerText(declaration.Owner));
        }
    }
    return {};
}
} // namespace pg::input
