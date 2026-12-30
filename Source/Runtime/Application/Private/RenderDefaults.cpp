#include "RenderDefaults.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <HostAssets.h>
#include <Result.h>
#include <expected>
#include <optional>
#include <string_view>
#include <utility>

namespace pg::app::detail
{
Status RenderDefaults::Acquire(asset::AssetManager& manager, const DefaultSelection& selection)
{
    RenderDefaults next;
    next.Selection = selection;
    const auto load = [&]<class T>(std::string_view role, asset::ProductId id, asset::AssetHandle<T>& handle) -> Status
    {
        Role = role;
        if (selection.OptionalTextures.contains(id))
        {
            return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidSource));
        }
        if (!handle)
        {
            auto held = asset::AssetRef<T>(id).LoadSynchronous(manager);
            if (!held)
            {
                return std::unexpected(held.error());
            }
            handle = std::move(*held);
        }
        return {};
    };
    if (selection.BaseColor)
    {
        if (auto result = load("baseColor", *selection.BaseColor, next.Textures[*selection.BaseColor]); !result)
        {
            return result;
        }
    }
    if (selection.Normal)
    {
        if (auto result = load("normal", *selection.Normal, next.Textures[*selection.Normal]); !result)
        {
            return result;
        }
    }
    if (selection.Geometry)
    {
        if (auto result = load("geometry", *selection.Geometry, next.Geometry); !result)
        {
            return result;
        }
    }
    if (selection.ErrorMaterial)
    {
        if (auto result = load("errorMaterial", *selection.ErrorMaterial, next.ErrorMaterial); !result)
        {
            return result;
        }
    }
    *this = std::move(next);
    return {};
}

std::optional<asset::ProductId> RenderDefaults::Substitute(asset::ProductId failed) const
{
    if (!Selection.BaseColor || *Selection.BaseColor == failed || !Selection.OptionalTextures.contains(failed) ||
        !Textures.contains(*Selection.BaseColor))
    {
        return {};
    }
    return Selection.BaseColor;
}

void RenderDefaults::Reset() noexcept { *this = {}; }
} // namespace pg::app::detail
