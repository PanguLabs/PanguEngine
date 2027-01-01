#pragma once
#include "EditorAssetAccess.h"
#include <AssetBudget.h>
#include <AssetIdentity.h>
#include <AssetLoadHandle.h>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pg::editor
{
struct AssetInspection
{
    ProductState Source;
    std::uint64_t Resident{};
    std::uint64_t Peak{};
    std::vector<asset::AssetHolders> Holders;
    std::vector<asset_tools::ProductId> Related;
    std::vector<asset::LoadReport> LoadFailures;
};

[[nodiscard]] AssetInspection InspectAsset(const EditorAssetAccess& access, asset_tools::ProductId id);
struct InspectorAction
{
    std::optional<scene::AssetId> Locate;
    bool Retry{};
    std::optional<asset::LoadReport> Failure;
};
[[nodiscard]] InspectorAction DrawAssetInspection(const EditorAssetAccess& access, asset_tools::ProductId id);
} // namespace pg::editor
