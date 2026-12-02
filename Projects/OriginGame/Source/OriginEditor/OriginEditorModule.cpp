#include "OriginEditorModule.h"
#include <ModuleDescriptor.h>
#include <Result.h>
#include <cstdio>

namespace pg::project::OriginEditor
{
const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kModuleId,
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "OriginEditor",
                .BuildIdentity = {},
            },
        .RegisterModule = [](auto&) noexcept -> Status
        {
            std::puts("OriginEditor registered for OriginGame");
            return {};
        },
    };
    return &kDefinition;
}
} // namespace pg::project::OriginEditor
