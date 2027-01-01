#pragma once

#include "DockingProject.h"

#include <AssetRecipeEnvelope.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <World.h>
#include <algorithm>
#include <array>
#include <expected>
#include <format>
#include <iterator>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::scene::test
{
inline constexpr AssetId kDockAsset{.Low = 0x100};
inline constexpr AssetId kShipAsset{.Low = 0x200};
inline constexpr AssetId kEngineAsset{.Low = 0x300};

inline void BindDockingComponents(ecs::World& world)
{
    const auto& native = world.Native();
    native.component<DockControl>();
    native.component<SceneSpatial>();
    native.component<SceneRenderable>();
    native.component<SceneReferences>();
}

[[nodiscard]] inline std::optional<std::string> ReadDockingSnapshot(ecs::World& world, const auto& find)
{
    const std::array keys{
        ObjectKey{.Placements = {}, .Node = {.Low = 0x101}},
        ObjectKey{.Placements = {}, .Node = {.Low = 0x102}},
        ObjectKey{.Placements = {}, .Node = {.Low = 0x103}},
        ObjectKey{.Placements = {{.Low = 0x110}}, .Node = {.Low = 0x201}},
        ObjectKey{.Placements = {{.Low = 0x110}, {.Low = 0x210}}, .Node = {.Low = 0x301}},
        ObjectKey{.Placements = {{.Low = 0x120}}, .Node = {.Low = 0x201}},
        ObjectKey{.Placements = {{.Low = 0x120}, {.Low = 0x210}}, .Node = {.Low = 0x301}},
    };
    struct Node
    {
        std::string Path;
        EntityRef Ref;
    };
    std::vector<Node> nodes;
    for (const auto& key : keys)
    {
        const auto ref = find(key);
        if (!ref || std::ranges::find(nodes, *ref, &Node::Ref) != nodes.end())
        {
            return std::nullopt;
        }
        std::string path;
        for (const auto& placement : key.Placements)
        {
            std::format_to(std::back_inserter(path), "/{:x}", placement.Low);
        }
        std::format_to(std::back_inserter(path), "/{:x}", key.Node.Low);
        nodes.push_back({.Path = std::move(path), .Ref = *ref});
    }
    const auto pathOf = [&](const std::optional<EntityRef>& ref) -> std::string_view
    {
        if (!ref)
        {
            return "-";
        }
        const auto node = std::ranges::find(nodes, *ref, &Node::Ref);
        return node != nodes.end() ? std::string_view{node->Path} : "?";
    };
    std::string snapshot;
    for (const auto& node : nodes)
    {
        const Result<flecs::entity> entity = world.Scenes().Resolve(node.Ref);
        const auto transform = world.Scenes().WorldTransform(node.Ref);
        if (!entity || !transform || !entity->has<SceneSpatial>())
        {
            return std::nullopt;
        }
        const auto& spatial = entity->get<SceneSpatial>();
        const auto out = std::back_inserter(snapshot);
        std::format_to(out, "{} local=", node.Path);
        for (const auto value : spatial.Local.Elements)
        {
            std::format_to(out, "{},", value);
        }
        std::format_to(out, " world=");
        for (const auto value : transform->Elements)
        {
            std::format_to(out, "{},", value);
        }
        if (const auto* resources = entity->try_get<SceneRenderable>())
        {
            if (!resources->Mesh.Product || !resources->Material.Product || resources->Mesh.Product->Kind != "Mesh" ||
                resources->Material.Product->Kind != "Material" || resources->Mesh.Product->SubId != 0 ||
                resources->Material.Product->SubId != 0)
            {
                return std::nullopt;
            }
            std::format_to(out, " mesh={} material={}", deployment::recipe::IdText(resources->Mesh.Product->Asset),
                           deployment::recipe::IdText(resources->Material.Product->Asset));
        }
        if (const auto* refs = entity->try_get<SceneReferences>())
        {
            std::format_to(out, " nullable={} required={}", pathOf(refs->Nullable), pathOf(refs->Required));
        }
        if (node.Path == "/101")
        {
            const auto* control = entity->try_get<DockControl>();
            if (control == nullptr || !control->Target)
            {
                return std::nullopt;
            }
            const auto target = world.Scenes().Resolve(*control->Target);
            if (!target || control->Target->World != node.Ref.World || control->Target == node.Ref)
            {
                return std::nullopt;
            }
            std::format_to(out, " dock-control=live");
        }
        snapshot.push_back('\n');
    }
    return snapshot;
}
} // namespace pg::scene::test
