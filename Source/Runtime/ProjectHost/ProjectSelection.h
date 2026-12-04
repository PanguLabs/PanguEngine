#pragma once

#include <ModuleIdentity.h>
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
    module::ModuleId Owner{};
};

[[nodiscard]] ProjectSelection LinkedGameSelection();
} // namespace pg::project
