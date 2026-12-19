#pragma once

#include <InputAction.h>
#include <RegistrationContext.h>

#include <expected>
#include <map>

namespace pg::input::detail
{
inline constexpr module::DeclarationId kActionSetKind{
    .Bytes =
        {
            std::byte{0xf5},
            std::byte{0x57},
            std::byte{0x6d},
            std::byte{0x18},
            std::byte{0x49},
            std::byte{0x01},
            std::byte{0x48},
            std::byte{0xa8},
            std::byte{0xbd},
            std::byte{0xc6},
            std::byte{0xcf},
            std::byte{0x82},
            std::byte{0x20},
            std::byte{0x5f},
            std::byte{0xb7},
            std::byte{0x1d},
        },
};
struct RegisteredAction
{
    module::ModuleId Owner;
    ValueKind Type;
    Behavior Mode;
};
using ActionRegistry = std::map<std::string, RegisteredAction, std::less<>>;
[[nodiscard]] std::string OwnerText(module::ModuleId owner);
[[nodiscard]] std::expected<void, std::string> CollectActions(ActionRegistry& registry,
                                                              const module::RegisteredDeclaration& declaration);
} // namespace pg::input::detail
