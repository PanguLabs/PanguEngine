#include "InputAction.h"
#include "ModuleDeclaration.h"
#include "ModuleDescriptor.h"
#include "Result.h"
#include "SessionModules.h"

#include <ActionSet.h>
#include <InputModule.h>

#include <array>
#include <cstddef>

namespace pg::input::test
{
namespace
{
Status Register(module::RegistrationContext& registration) noexcept
{
    constexpr module::DeclarationId kId{.Bytes = {std::byte{2}}};
#ifdef PG_INPUT_REPLACEMENT
    const std::array actions{Describe(kReplacementAction)};
#else
    const std::array actions{Describe(kPluginAction)};
#endif
    return DeclareActionSet(registration, kId, actions);
}
constexpr std::array kDependencies{
    module::ModuleDependency{.Id = kInputModuleId, .Version = {.Major = 1}},
    module::ModuleDependency{.Id = kGameId, .Version = {.Major = 1}},
};
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kPluginId,
            .Version = {.Major = 1},
            .Dependencies = kDependencies,
            .DisplayName = "SessionPlugin",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace
#ifdef PG_INPUT_REPLACEMENT
const module::ModuleDefinition* QueryReplacement() noexcept { return &kDefinition; }
#else
const module::ModuleDefinition* QueryPlugin() noexcept { return &kDefinition; }
#endif
} // namespace pg::input::test
