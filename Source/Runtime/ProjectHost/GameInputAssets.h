#pragma once
#include <InputAssets.h>
#include <functional>
#include <string>
#include <string_view>

namespace pg::deployment
{
struct DeploymentView;
}

namespace pg::app
{
class HostAssets;
}
namespace pg::deployment
{
struct Startup;
}
namespace pg::project
{
struct ProjectSelection;
struct LoadedStage;
[[nodiscard]] Status LoadStageMappings(app::HostAssets& assets, const deployment::Startup& startup, LoadedStage& loaded,
                                       std::string& diagnostic);
[[nodiscard]] Result<input::MappingBundle> ReadBundleInput(std::string_view settings, std::string_view assetRoot,
                                                           std::string& diagnostic);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error,
                                                         const std::function<void(std::string_view)>& onRead);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const deployment::DeploymentView& view,
                                                         std::string& diagnostic);
} // namespace pg::project
