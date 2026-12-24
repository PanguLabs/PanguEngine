#pragma once

#include "DesktopLaunch.h"
#include "ProjectSelection.h"

#include <InputAssets.h>
#include <ModuleError.h>

#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::project
{
[[nodiscard]] inline Result<input::MappingBundle> ReadMobileInput(std::string_view settings,
                                                                  const input::ReadAsset& read, std::string& diagnostic)
{
    ProjectSelection selection;
    if (const auto status = ReadDesktopSettings(settings, selection, diagnostic); !status)
    {
        return std::unexpected(status.error());
    }
    return input::LoadRecipes(selection.Input, read, diagnostic);
}

[[nodiscard]] inline Status ReadMobileInputBytes(std::span<std::byte> remaining, const auto& read)
{
    while (!remaining.empty())
    {
        const auto count = read(remaining);
        if (count <= 0 || std::cmp_greater(count, remaining.size()))
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        remaining = remaining.subspan(static_cast<std::size_t>(count));
    }
    return {};
}
} // namespace pg::project
