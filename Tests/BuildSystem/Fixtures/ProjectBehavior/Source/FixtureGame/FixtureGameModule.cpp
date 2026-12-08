#include "FixtureGameModule.h"
#include <ModuleDescriptor.h>
#include <Result.h>

namespace pg::project::FixtureGame
{
const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kModuleId,
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "FixtureGame",
                .BuildIdentity = {},
            },
        .RegisterModule = [](auto&) noexcept -> Status { return {}; },
    };
    return &kDefinition;
}
} // namespace pg::project::FixtureGame
