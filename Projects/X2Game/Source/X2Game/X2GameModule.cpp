#include "X2GameModule.h"
#include <ModuleDescriptor.h>
#include <Result.h>

namespace pg::project::X2Game
{
const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kModuleId,
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "X2Game",
                .BuildIdentity = {},
            },
        .RegisterModule = [](auto&) noexcept -> Status { return {}; },
    };
    return &kDefinition;
}
} // namespace pg::project::X2Game
