#pragma once

#include <ModuleIdentity.h>
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include <InputManifest.h>
#include <WindowTypes.h>
#endif
#include <map>
#include <string>
#include <vector>

namespace pg::project
{
struct ProjectSelection
{
    std::string Name;
    std::string ModuleText;
    std::string ShaderRoot;
    std::vector<std::string> ShaderFiles;
    std::string AssetRoot;
    std::map<std::string, std::string> AssetFiles;
    module::ModuleId Owner{};
#ifdef PG_PROJECT_DESKTOP_SETTINGS
    window::Settings Window{};
    input::InputManifest Input{};
#endif
};

[[nodiscard]] ProjectSelection LinkedGameSelection();
} // namespace pg::project
