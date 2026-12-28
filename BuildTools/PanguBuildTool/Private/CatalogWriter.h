#pragma once

#include <Deployment/Catalog.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <span>
#include <string>
#include <vector>

namespace pg::build
{
struct StageView;

[[nodiscard]] ddc::Result<std::vector<deployment::Catalog>>
MakeCatalogs(const StageView& view, const deployment::Identity& identity, std::span<const std::string> exportedTags);
[[nodiscard]] ddc::Result<ddc::Bytes> EncodeCatalog(const deployment::Catalog& catalog);
} // namespace pg::build
