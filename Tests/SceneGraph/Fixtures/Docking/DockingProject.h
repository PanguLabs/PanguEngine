#pragma once

#include <EcsError.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <World.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <flecs.h>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace pg::scene::test
{
inline constexpr ComponentId kDockControlComponent{.High = 0x1000000000000000, .Low = 1};
inline constexpr ValueTypeId kDockControlType{.High = 0x1000000000000000, .Low = 2};
inline constexpr FieldId kDockControlField{.High = 0x1000000000000000, .Low = 3};
inline constexpr AssetId kDockControlAsset{.Low = 0xd10};
inline const ObjectKey kDockControlObject{.Placements = {}, .Node = {.Low = 0xd11}};
inline const ObjectKey kAlternateControlObject{.Placements = {}, .Node = {.Low = 0xd12}};

struct DockControl
{
    std::optional<EntityRef> Target;
};

struct DockControlTargets
{
    SceneInstanceId Instance;
    enum class GroupFault : std::uint8_t
    {
        kNone,
        kDuplicate,
        kUnknown,
    };
    GroupFault Fault{};
};

class PrepareDockControl final : public PreparedComponent
{
public:
    void Install(flecs::entity target, const PublishedEntities& entities) noexcept override
    {
        const auto ref = entities.Reference(kDockControlField);
        target.set<DockControl>({.Target = ref});
        if (ref)
        {
            std::puts("Docking project control installed");
        }
    }
};

[[nodiscard]] inline Status PrepareDocking(ecs::World& world) noexcept
{
    const FieldDescription field{
        .Type = kDockControlType,
        .Kind = FieldKind::kRequiredReference,
        .TargetComponent = {},
        .MustBePresent = true,
    };
    auto& graph = world.Scenes();
    const auto registered = graph.RegisterComponent(
        kDockControlComponent,
        SceneComponentAdapter{{{kDockControlField, field}},
                              world.Native().component<DockControl>().id(),
                              [](const ComponentRecipe&, const SceneReadView&,
                                 SceneReport&) noexcept -> Result<std::unique_ptr<PreparedComponent>>
                              { return std::make_unique<PrepareDockControl>(); }});
    if (!registered)
    {
        return registered;
    }

    // 提前发布本 World 的动态目标，保留它的真实 World 与实例身份。
    const auto control = graph.CommitAtSafePoint(LoadScene{
        .Recipe =
            {
                .Placement = {},
                .Asset = kDockControlAsset,
                .Anchor = {},
                .Nodes =
                    {
                        {
                            .Key = kDockControlObject,
                            .SourceAsset = kDockControlAsset,
                            .Name = "Dock control tower",
                            .Parent = {},
                            .Components = {},
                        },
                        {
                            .Key = kAlternateControlObject,
                            .SourceAsset = kDockControlAsset,
                            .Name = "Alternate control tower",
                            .Parent = {},
                            .Components = {},
                        },
                    },
            },
        .Bindings = {},
        .Instances = {},
    });
    if (!control || !control->Instance)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    world.Native().component<DockControlTargets>();
    world.Native().set<DockControlTargets>({.Instance = *control->Instance});
    return {};
}

[[nodiscard]] inline Status BindDocking(ecs::World& world, const SceneRecipe& recipe,
                                        std::vector<SceneExternalBindings>& bindings) noexcept
{
    const auto& targets = world.Native().get<DockControlTargets>();
    for (const auto& instance : recipe.Instances)
    {
        std::set<std::string> names;
        for (const auto& node : instance.Nodes)
        {
            const auto control = std::ranges::find(node.Components, kDockControlComponent, &ComponentRecipe::Id);
            if (control == node.Components.end())
            {
                continue;
            }
            const auto field = std::ranges::find(control->Fields, kDockControlField, &FieldRecipe::Id);
            const auto* ref = field == control->Fields.end() ? nullptr : std::get_if<ReferenceRecipe>(&field->Data);
            if (ref != nullptr &&
                (ref->ExternalBinding == "dock-control" || ref->ExternalBinding == "dock-control-alt"))
            {
                names.insert(ref->ExternalBinding);
            }
        }
        if (names.empty())
        {
            continue;
        }
        SceneExternalBindings resolved{.Placement = instance.Placement, .Bindings = {}};
        for (const auto& name : names)
        {
            resolved.Bindings.push_back({
                .Name = name,
                .Instance = targets.Instance,
                .Object = name == "dock-control" ? kDockControlObject : kAlternateControlObject,
            });
        }
        bindings.push_back(std::move(resolved));
    }
    if (!bindings.empty() && targets.Fault != DockControlTargets::GroupFault::kNone)
    {
        auto extra = bindings.front();
        if (targets.Fault == DockControlTargets::GroupFault::kUnknown)
        {
            extra.Placement.push_back(PlacementId{.Low = 0xd13});
        }
        bindings.push_back(std::move(extra));
    }
    return {};
}
} // namespace pg::scene::test
