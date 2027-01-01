#pragma once
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <HostAssets.h>
#include <RenderAssets.h>
#include <Result.h>
#include <map>
#include <optional>
#include <string_view>

namespace pg::app::detail
{
class RenderDefaults final
{
public:
    [[nodiscard]] Status Acquire(asset::AssetManager& manager, const DefaultSelection& selection);
    [[nodiscard]] std::optional<asset::ProductId> Substitute(asset::ProductId failed, bool preview = false) const;
    [[nodiscard]] std::optional<asset::ProductId> PreviewMesh(asset::ProductId failed) const;
    [[nodiscard]] std::optional<asset::ProductId> PreviewMaterial(asset::ProductId failed) const;
    [[nodiscard]] std::string_view FailedRole() const noexcept { return Role; }
    void Reset() noexcept;

private:
    DefaultSelection Selection;
    std::map<asset::ProductId, asset::AssetHandle<TextureAsset>> Textures;
    asset::AssetHandle<MeshAsset> Geometry;
    asset::AssetHandle<MaterialAsset> ErrorMaterial;
    std::string_view Role;
};
} // namespace pg::app::detail
