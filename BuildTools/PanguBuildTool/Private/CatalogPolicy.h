#pragma once

#include <Deployment/CatalogSet.h>
#include <DerivedDataKey.h>
#include <InputMapping.h>
#include <vector>

namespace pg::asset_tools
{
struct AssetDomainInputs;
}

namespace pg::build
{
struct StageView;

struct StartupInputs
{
    std::vector<input::MappingId> Mappings;
    std::vector<input::MappingActivation> InitialMappings;
};

[[nodiscard]] ddc::Result<deployment::InstallMap> BuildInstallMap(const StageView& view,
                                                                  const asset_tools::AssetDomainInputs& domains);
[[nodiscard]] ddc::Result<StartupInputs> CheckStageInputs(const StageView& view, const deployment::CatalogIndex& index);
} // namespace pg::build
