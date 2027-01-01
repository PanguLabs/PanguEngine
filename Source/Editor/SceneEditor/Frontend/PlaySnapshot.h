#pragma once

#include "EditorAssetAccess.h"
#include <AssetIdentity.h>
#include <AssetIdentityTypes.h>
#include <InputAssets.h>
#include <InputManifest.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace pg::editor
{
class SceneWorkspace;
enum class PlayPolicy : std::uint8_t
{
    kStrict,
    kAllowFallback,
};
struct PlayDependency
{
    ProductState Source;
    std::uint64_t Generation{};
    std::uint64_t Revision{};
};

struct PlaySnapshot
{
    PlayPolicy Policy{};
    scene::AssetId Project;
    scene::AssetId Root;
    std::vector<ProductEdge> Roots;
    scene::SceneRecipe Recipe;
    std::uint64_t Revision{};
    input::InputManifest Manifest;
    input::MappingBundle Input;
    std::uint64_t Domain{};
    std::map<asset_tools::ProductId, PlayDependency> Dependencies;
    std::vector<asset_tools::ProductId> Missing;
};

[[nodiscard]] pg::Status ConfirmPlayFallbacks(const SceneWorkspace& workspace, scene::AssetId root,
                                              const EditorAssetIndex& index, const EditorAssetAccess& assets,
                                              const PlaySnapshot& started, std::span<const asset::ProductId> replaced,
                                              std::string& diagnostic);

[[nodiscard]] asset::ProductId RuntimeProduct(asset_tools::ProductId id) noexcept;
[[nodiscard]] pg::Result<PlaySnapshot> PreparePlay(SceneWorkspace& workspace, scene::AssetId root,
                                                   const EditorAssetIndex& index, const EditorAssetAccess& assets,
                                                   PlayPolicy policy = PlayPolicy::kStrict);
[[nodiscard]] pg::Result<PlaySnapshot> PreparePlay(SceneWorkspace& workspace, scene::AssetId root,
                                                   const EditorAssetIndex& index, const EditorAssetAccess& assets,
                                                   PlayPolicy policy, std::string& diagnostic);
} // namespace pg::editor
