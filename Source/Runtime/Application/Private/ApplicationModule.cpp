#include "AssetLoaderBridge.h"
#include <ApplicationModule.h>
#include <RegistrationContext.h>
#include <Result.h>

#include <InputModule.h>
#include <ModuleDescriptor.h>
#include <RenderAssets.h>
#include <RendererModule.h>

#include <array>

namespace pg::app
{
namespace
{
Status Register(module::RegistrationContext& context) noexcept
{
    if (auto declared = RegisterHostAssets(context); !declared)
    {
        return declared;
    }
    return RegisterRenderLoaders(context);
}
constexpr std::array kDependencies{
    module::ModuleDependency{.Id = input::kInputModuleId, .Version = {.Major = 1}},
    module::ModuleDependency{.Id = renderer::kRendererModuleId, .Version = {.Major = 1}},
};
constexpr module::ModuleDefinition kDefinition{
    .Descriptor =
        {
            .Id = kApplicationModuleId,
            .Version = {.Major = 1},
            .Dependencies = kDependencies,
            .DisplayName = "Application",
            .BuildIdentity = {},
        },
    .RegisterModule = Register,
};
} // namespace

const module::ModuleDefinition* QueryApplicationModule() noexcept { return &kDefinition; }
} // namespace pg::app
