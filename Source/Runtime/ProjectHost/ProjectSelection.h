#pragma once

#include "Deployment/Catalog.h"
#include <ModuleIdentity.h>
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include <InputManifest.h>
#include <WindowTypes.h>
#endif
#include <map>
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
    std::string AssetRoot;
    std::map<std::string, std::string> AssetFiles;
    module::ModuleId Owner{};
    std::optional<DeploymentRequest> Deployment = std::nullopt;
#ifdef PG_PROJECT_DESKTOP_SETTINGS
    window::Settings Window{};
    input::InputManifest Input{};
#endif
};

[[nodiscard]] ProjectSelection LinkedGameSelection();
} // namespace pg::project
