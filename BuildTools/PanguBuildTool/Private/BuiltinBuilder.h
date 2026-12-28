#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pg::build
{
struct BoundProduct
{
    asset_tools::CookOwner Owner;
    asset_tools::ProductId Id;
    asset_tools::AssetKind Kind{};
    std::vector<asset_tools::PlannedReference> References;
    std::string Member;
    std::string Purpose;
    std::string Format;
    std::uint32_t Version{};
    std::uint64_t Length{};
    ddc::ContentHash Hash;
    ddc::Bytes Bytes;
    ddc::BuildKey BuildKey;
    std::vector<ddc::InputDigest> OriginalInputs;
    std::shared_ptr<const asset_tools::RegistrySnapshot> Snapshot;
};

[[nodiscard]] ddc::Result<ddc::Request> DescribeTask(const asset_tools::BuildTask& task);
[[nodiscard]] ddc::Result<std::vector<BoundProduct>> BindProducts(const asset_tools::BuildTask& task,
                                                                  const ddc::Lease& lease);
} // namespace pg::build
