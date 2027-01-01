#pragma once

#include "Deployment/Catalog.h"
#include <ModuleIdentity.h>
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include <WindowTypes.h>
#endif
#include <optional>
#include <string>
#include <vector>

namespace pg::project
{
struct DeploymentRequest
{
    deployment::Identity Identity;
    std::string Entry;

    bool operator==(const DeploymentRequest&) const = default;
};

struct ProjectSelection
{
    std::string Name;
    std::string ModuleText;
    std::string ShaderRoot;
    std::vector<std::string> ShaderFiles;
    module::ModuleId Owner{};
    std::optional<DeploymentRequest> Deployment = std::nullopt;
#ifdef PG_PROJECT_DESKTOP_SETTINGS
    window::Settings Window{};
#endif
};

[[nodiscard]] ProjectSelection LinkedGameSelection();
} // namespace pg::project
