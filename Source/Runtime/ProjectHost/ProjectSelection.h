#pragma once

#include <ModuleIdentity.h>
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
};

[[nodiscard]] ProjectSelection LinkedGameSelection();
} // namespace pg::project
