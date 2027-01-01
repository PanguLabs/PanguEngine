#pragma once
#include <InputAssets.h>
#include <string>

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
struct LoadedStage;
[[nodiscard]] Status LoadStageMappings(app::HostAssets& assets, const deployment::Startup& startup, LoadedStage& loaded,
                                       std::string& diagnostic);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const deployment::DeploymentView& view,
                                                         std::string& diagnostic);
} // namespace pg::project
