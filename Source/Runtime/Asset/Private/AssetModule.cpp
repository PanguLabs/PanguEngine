#include <AssetModule.h>

#include <FoundationModule.h>
#include <ModuleBuiltin.h>
#include <ModuleDescriptor.h>
#include <Result.h>
#include <TaskModule.h>
#include <array>

namespace pg::asset
{
namespace
{
Status Register(module::RegistrationContext& /*context*/) noexcept { return {}; }

constexpr std::array kDependencies{
    module::ModuleDependency{.Id = module::kFoundationModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
    module::ModuleDependency{.Id = module::kModuleRuntimeModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
    module::ModuleDependency{.Id = task::kTaskModuleId, .Version = {.Major = 1, .Minor = 0, .Patch = 0}},
};
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kAssetModuleId,
            .Version = {.Major = 1, .Minor = 0, .Patch = 0},
            .ProtocolVersion = 1,
            .Dependencies = kDependencies,
            .DisplayName = "Asset",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace

const module::ModuleDefinition* QueryAssetModule() noexcept { return &kDefinition; }
} // namespace pg::asset
