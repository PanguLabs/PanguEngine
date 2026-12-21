#include <WindowModule.h>

#include <ModuleBuiltin.h>
#include <ModuleDescriptor.h>
#include <Result.h>
#include <array>

namespace pg::window
{
namespace
{
Status Register(module::RegistrationContext& /*context*/) noexcept { return {}; }
constexpr std::array kDependencies{
    module::ModuleDependency{.Id = module::kModuleRuntimeModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
};
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kWindowModuleId,
            .Version = {.Major = 1, .Minor = 0, .Patch = 0},
            .ProtocolVersion = 1,
            .Dependencies = kDependencies,
            .DisplayName = "Window",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace
const module::ModuleDefinition* QueryWindowModule() noexcept { return &kDefinition; }
} // namespace pg::window
