#include <TaskModule.h>

#include <FoundationModule.h>
#include <ModuleBuiltin.h>
#include <ModuleDescriptor.h>
#include <Result.h>
#include <array>

namespace pg::task
{
namespace
{
Status Register(module::RegistrationContext& /*context*/) noexcept { return {}; }

constexpr std::array kDependencies{
    module::ModuleDependency{.Id = module::kFoundationModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
    module::ModuleDependency{.Id = module::kModuleRuntimeModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
};
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kTaskModuleId,
            .Version = {.Major = 1, .Minor = 0, .Patch = 0},
            .ProtocolVersion = 1,
            .Dependencies = kDependencies,
            .DisplayName = "Task",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace

const module::ModuleDefinition* QueryTaskModule() noexcept { return &kDefinition; }
} // namespace pg::task
