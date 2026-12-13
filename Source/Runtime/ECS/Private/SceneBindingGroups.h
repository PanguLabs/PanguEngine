#pragma once

#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <algorithm>
#include <expected>
#include <map>
#include <span>
#include <vector>

namespace pg::scene::detail
{
using BindingsByPlacement = std::map<std::vector<PlacementId>, const std::vector<ExternalBinding>*>;

// 只在当前组合中按放置登记，每个放置最多一组。
[[nodiscard]] inline std::expected<BindingsByPlacement, const SceneExternalBindings*>
IndexExternalBindingGroups(std::span<const InstanceRecipe> recipe, std::span<const SceneExternalBindings> groups)
{
    BindingsByPlacement selected;
    for (const auto& group : groups)
    {
        if (std::ranges::find(recipe, group.Placement, &InstanceRecipe::Placement) == recipe.end() ||
            !selected.try_emplace(group.Placement, &group.Bindings).second)
        {
            return std::unexpected(&group);
        }
    }
    return selected;
}
} // namespace pg::scene::detail
