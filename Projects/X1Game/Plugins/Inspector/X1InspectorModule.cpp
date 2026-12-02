#include "X1InspectorModule.h"
#include <ModuleDescriptor.h>
#include <Result.h>

namespace pg::inspector
{
const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kModuleId,
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "X1Inspector",
                .BuildIdentity = {},
            },
        .RegisterModule = [](auto&) noexcept -> Status { return {}; },
    };
    return &kDefinition;
}
} // namespace pg::inspector
