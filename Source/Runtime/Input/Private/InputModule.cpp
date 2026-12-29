#include <InputModule.h>
#include <MappingAsset.h>

#include <EngineHostModule.h>
#include <ModuleBuiltin.h>
#include <ModuleDescriptor.h>
#include <array>

namespace pg::input
{
namespace
{
constexpr std::array kDependencies{
    module::ModuleDependency{.Id = module::kModuleRuntimeModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
    module::ModuleDependency{.Id = engine::kEngineHostModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
};
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kInputModuleId,
            .Version = {.Major = 1, .Minor = 0, .Patch = 0},
            .ProtocolVersion = 1,
            .Dependencies = kDependencies,
            .DisplayName = "Input",
            .BuildIdentity = {},
        },
    .RegisterModule = RegisterMappingLoader,
};
} // namespace
const module::ModuleDefinition* QueryInputModule() noexcept { return &kDefinition; }
} // namespace pg::input
