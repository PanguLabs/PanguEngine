#pragma once

#include "Deployment/Entry.h"

#include <InputAssets.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <WindowTypes.h>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace pg::project
{
struct DeploymentRequest;

struct StageStartup
{
    deployment::DeploymentView View;
    std::optional<scene::SceneRecipe> Recipe;
    input::MappingBundle Mappings;
    window::Settings Window;
    std::string AssetRoot;
    std::map<std::string, std::string> AssetFiles;
};

// 包读取保留相对根。文件部署通过 OpenStageStartup 提供 Forge 实际路径。
[[nodiscard]] Result<StageStartup> ReadStageStartup(deployment::DeploymentView view, std::string_view scene,
                                                    std::string& diagnostic);
[[nodiscard]] Result<StageStartup> OpenStageStartup(const std::filesystem::path& root, const DeploymentRequest& request,
                                                    deployment::Layout layout, std::string_view scene,
                                                    std::string& diagnostic);
} // namespace pg::project
