#include "SceneGraphState.h"

#include <EcsError.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <flecs.h>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::scene::detail
{
namespace
{
[[nodiscard]] bool IsInSubtree(const TransformView& view, ecs_entity_t entity, ecs_entity_t root) noexcept
{
    for (; entity != 0; entity = view.Parent(entity))
    {
        if (entity == root)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool HasSiblingName(const ecs_world_t* world, ecs_entity_t parent, ecs_entity_t entity) noexcept
{
    const auto* name = ecs_get_name(world, entity);
    if (name == nullptr)
    {
        return false;
    }
    // 原生查找会解析数字实体 ID。比较实际子节点的字面名称，覆盖 disabled 等子节点。
    const std::string_view nativeName(name);
    auto children = ecs_children(world, parent);
    while (ecs_children_next(&children))
    {
        const auto siblings = std::span{children.entities, static_cast<std::size_t>(children.count)};
        if (std::ranges::any_of(siblings,
                                [&](ecs_entity_t sibling)
                                {
                                    const auto* siblingName = ecs_get_name(world, sibling);
                                    return sibling != entity && siblingName != nullptr && nativeName == siblingName;
                                }))
        {
            ecs_iter_fini(&children);
            return true;
        }
    }
    return false;
}

void EraseObjects(InstanceSlot& instance, const std::vector<EntityRef>& objects) noexcept
{
    std::erase_if(instance.Objects,
                  [&](const auto& object) { return std::ranges::binary_search(objects, object.second); });
}

void DescribeNode(const SceneGraphState& state, SceneReport& report, EntityRef node) noexcept
{
    report.Node = node;
    report.Instance = state.OwningInstance(node.Entity);
    if (report.Instance)
    {
        const auto* instance = state.FindInstance(*report.Instance);
        report.Asset = instance->Asset;
        report.Placements = instance->Placements;
    }
}
} // namespace

EntityRef SceneGraphState::Ref(ecs_entity_t entity) const noexcept
{
    return {.World = World, .Entity = entity, .Serial = EntitySerials.at(entity)};
}

std::optional<SceneInstanceId> SceneGraphState::OwningInstance(ecs_entity_t entity) const noexcept
{
    if (!EntitySerials.contains(entity) || !ecs_is_alive(Native, entity))
    {
        return std::nullopt;
    }
    const TransformView view(*this);
    for (auto parent = view.Parent(entity); parent != 0; parent = view.Parent(entity))
    {
        entity = parent;
    }
    for (std::size_t index = 0; index < Instances.size(); ++index)
    {
        const auto& instance = Instances.at(index);
        if (instance.Root == entity)
        {
            return SceneInstanceId{
                .World = World,
                .Slot = static_cast<std::uint32_t>(index + 1),
                .Generation = instance.Generation,
            };
        }
    }
    return std::nullopt;
}

void SceneGraphState::ApplySpatial(ecs_world_t* destination, const std::map<ecs_entity_t, SpatialEdit>& edits) noexcept
{
    for (const auto& [entity, edit] : edits)
    {
        if (edit.UseWorldSpace)
        {
            Recovering.insert(entity);
        }
        else
        {
            Recovering.erase(entity);
        }
        flecs::entity(destination, entity).set(edit.Value);
    }
}

Result<SceneChange> SceneGraphState::Move(EntityRef node, EntityRef parent, bool transfer, SceneReport& report) noexcept
{
    if (!IsAlive(node) || !IsAlive(parent))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    const auto source = OwningInstance(node.Entity);
    const auto destination = OwningInstance(parent.Entity);
    const TransformView before(*this);
    if (!source || !destination || (*source != *destination) != transfer || before.Parent(node.Entity) == 0 ||
        IsInSubtree(before, parent.Entity, node.Entity))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneHierarchy));
    }
    if (HasSiblingName(Native, parent.Entity, node.Entity))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneHierarchy));
    }

    TransformView after(*this);
    after.ParentChanges.emplace(node.Entity, parent.Entity);
    std::vector<EntityRef> moved;
    std::map<ecs_entity_t, AffineTransform> preserved;
    for (const auto& [entity, serial] : EntitySerials)
    {
        if (!IsInSubtree(before, entity, node.Entity))
        {
            continue;
        }
        moved.push_back({.World = World, .Entity = entity, .Serial = serial});
        const auto path = after.Path(entity);
        if (!path)
        {
            DescribeNode(*this, report, Ref(entity));
            return std::unexpected(path.error());
        }
        if (before.Spatial(entity) == nullptr || before.Dependency(entity) == after.Dependency(entity))
        {
            continue;
        }
        const auto world = before.Evaluate(entity);
        if (!world)
        {
            DescribeNode(*this, report, Ref(entity));
            return std::unexpected(world.error());
        }
        preserved.emplace(entity, *world);
    }
    for (const auto& [entity, world] : preserved)
    {
        const auto dependency = after.Dependency(entity);
        const auto parentWorld = dependency ? after.Evaluate(*dependency, preserved)
                                            : Result<AffineTransform>(std::unexpected(dependency.error()));
        const auto* spatial = before.Spatial(entity);
        const auto local = parentWorld ? SolveLocal(*parentWorld, world, spatial->Local)
                                       : Result<AffineTransform>(std::unexpected(parentWorld.error()));
        if (!local)
        {
            DescribeNode(*this, report, Ref(entity));
            return std::unexpected(local.error());
        }
        after.Edits.emplace(entity, SpatialEdit{.Value = {.Local = *local, .Origin = spatial->Origin}});
    }

    const std::unique_ptr<ecs_world_t, decltype(&ecs_stage_free)> stage(ecs_stage_new(Native), ecs_stage_free);
#if PG_ENABLE_ASSERTS
    ControlledWrite = true;
#endif
    flecs::entity(stage.get(), node.Entity).child_of(parent.Entity);
    ApplySpatial(stage.get(), after.Edits);
    ecs_merge(stage.get());
#if PG_ENABLE_ASSERTS
    ControlledWrite = false;
#endif
    if (transfer)
    {
        // 运行时转移让旧内容键失效。目标实例同名内容保留本次放置的含义。
        EraseObjects(Instances.at(source->Slot - 1), moved);
    }
    return SceneChange{
        .Kind = SceneChangeKind::kModified,
        .Request = report.Request,
        .Instance = *destination,
        .Entities = std::move(moved),
        .PreviousInstance = transfer ? source : std::nullopt,
    };
}

Result<SceneChange> SceneGraphState::Commit(const Reparent& command, SceneReport& report) noexcept
{
    return Move(command.Node, command.Parent, false, report);
}

Result<SceneChange> SceneGraphState::Commit(const Transfer& command, SceneReport& report) noexcept
{
    return Move(command.Root, command.NewParent, true, report);
}

Result<SceneChange> SceneGraphState::ChangeOrigin(EntityRef node, std::optional<EntityRef> origin,
                                                  const std::optional<AffineTransform>& local,
                                                  SceneReport& report) noexcept
{
    if (!IsAlive(node) || (origin && !IsAlive(*origin)))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    const TransformView before(*this);
    const auto* old = before.Spatial(node.Entity);
    if (old == nullptr || (local && !local->IsValid()))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    }
    TransformView after(*this);
    auto& edit =
        after.Edits.emplace(node.Entity, SpatialEdit{.Value = {.Local = local.value_or(old->Local), .Origin = origin}})
            .first->second;
    const auto dependency = after.Dependency(node.Entity);
    if (!dependency)
    {
        return std::unexpected(dependency.error());
    }
    // 有效参照相同时保留 Local，包括零缩放暂时遮蔽的局部分量。
    if (!local && before.Dependency(node.Entity) != dependency)
    {
        const auto world = before.Evaluate(node.Entity);
        if (!world)
        {
            return std::unexpected(world.error());
        }
        const auto parentWorld = after.Evaluate(*dependency);
        if (!parentWorld)
        {
            return std::unexpected(parentWorld.error());
        }
        const auto solved = SolveLocal(*parentWorld, *world, old->Local);
        if (!solved)
        {
            return std::unexpected(solved.error());
        }
        edit.Value.Local = *solved;
    }
    if (const auto result = after.Evaluate(node.Entity); !result)
    {
        return std::unexpected(result.error());
    }
    ApplySpatial(Native, after.Edits);
    return SceneChange{
        .Kind = SceneChangeKind::kModified,
        .Request = report.Request,
        .Instance = OwningInstance(node.Entity).value_or(SceneInstanceId{}),
        .Entities = {node},
    };
}

Result<SceneChange> SceneGraphState::Commit(const Attach& command, SceneReport& report) noexcept
{
    return ChangeOrigin(command.Node, command.Origin, command.Local, report);
}

Result<SceneChange> SceneGraphState::Commit(const Detach& command, SceneReport& report) noexcept
{
    return ChangeOrigin(command.Node, {}, command.Local, report);
}

Result<ResidencyId> SceneGraphState::Commit(const Retain& command, SceneReport& report) noexcept
{
    if (FindInstance(command.Instance) == nullptr)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
    }
    if (command.Owner.empty())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneResidency));
    }
    const ResidencyId id{.World = World, .Sequence = report.Request.Sequence};
    Residencies.emplace(id, Residency{.Instance = command.Instance, .Owner = command.Owner});
    return id;
}

Status SceneGraphState::Commit(const Release& command, SceneReport& report) noexcept
{
    const auto found = Residencies.find(command.Id);
    if (found == Residencies.end())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneResidency));
    }
    report.Instance = found->second.Instance;
    Residencies.erase(found);
    return {};
}

Result<SceneChange> SceneGraphState::Commit(const Unload& command, SceneReport& report) noexcept
{
    const auto* found = FindInstance(command.Instance);
    if (found == nullptr)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
    }
    for (const auto& [id, residency] : Residencies)
    {
        if (residency.Instance == command.Instance)
        {
            report.Holders.push_back({.Id = id, .Owner = residency.Owner});
        }
    }
    if (!report.Holders.empty())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kSceneRetained));
    }
    return Remove(Ref(found->Root), command.Instance, SceneChangeKind::kRetired, report);
}

Result<SceneChange> SceneGraphState::Commit(const Destroy& command, SceneReport& report) noexcept
{
    if (!IsAlive(command.Node))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    const auto owner = OwningInstance(command.Node.Entity);
    if (!owner)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneHierarchy));
    }
    if (FindInstance(*owner)->Root == command.Node.Entity)
    {
        return Commit(Unload{*owner}, report);
    }
    return Remove(command.Node, *owner, SceneChangeKind::kDestroyed, report);
}

Status SceneGraphState::PlanDetachment(const std::map<ecs_entity_t, EntityRef>& retired, TransformView& after,
                                       SceneChange& change, SceneReport& report) const noexcept
{
    const TransformView before(*this);
    std::map<ecs_entity_t, EntityRef> followers;
    for (const auto& [entity, serial] : EntitySerials)
    {
        const auto* spatial = after.Spatial(entity);
        if (retired.contains(entity) || spatial == nullptr || !spatial->Origin)
        {
            continue;
        }
        const auto target = retired.find(spatial->Origin->Entity);
        if (target == retired.end() || target->second != *spatial->Origin)
        {
            continue;
        }
        const auto world = before.Evaluate(entity);
        if (!world)
        {
            DescribeNode(*this, report, EntityRef{.World = World, .Entity = entity, .Serial = serial});
            report.Target = spatial->Origin;
            return std::unexpected(world.error());
        }
        followers.emplace(entity, *spatial->Origin);
        after.Edits.insert_or_assign(entity,
                                     SpatialEdit{.Value = {.Local = *world, .Origin = {}}, .UseWorldSpace = true});
    }

    // 先为所有直接跟随者固定世界姿态，再逐条尝试恢复继承，以保留跟随者之间的依赖。
    for (const auto& [entity, target] : followers)
    {
        const auto node = Ref(entity);
        change.DetachedFollowers.push_back(node);
        if (const auto restored = after.RestoreInheritance(entity); !restored)
        {
            report.FollowerFallbacks.push_back({
                .Node = node,
                .Target = target,
                .Instance = OwningInstance(entity).value_or(SceneInstanceId{}),
                .Reason = restored.error() == ecs::MakeEcsError(ecs::EcsError::kSceneTransformCycle)
                              ? TransformFallbackReason::kCycle
                              : TransformFallbackReason::kUnrepresentable,
            });
        }
    }
    return {};
}

Result<SceneChange> SceneGraphState::Remove(EntityRef root, SceneInstanceId owner, SceneChangeKind kind,
                                            SceneReport& report) noexcept
{
    const TransformView before(*this);
    std::map<ecs_entity_t, EntityRef> retired;
    SceneChange change{.Kind = kind, .Request = report.Request, .Instance = owner, .Entities = {}};
    for (const auto& [entity, serial] : EntitySerials)
    {
        if (IsInSubtree(before, entity, root.Entity))
        {
            const EntityRef ref{.World = World, .Entity = entity, .Serial = serial};
            retired.emplace(entity, ref);
            change.Entities.push_back(ref);
        }
    }
    TransformView after(*this);
    if (const auto planned = PlanDetachment(retired, after, change, report); !planned)
    {
        return std::unexpected(planned.error());
    }
    const std::unique_ptr<ecs_world_t, decltype(&ecs_stage_free)> stage(ecs_stage_new(Native), ecs_stage_free);
#if PG_ENABLE_ASSERTS
    ControlledWrite = true;
#endif
    ApplySpatial(stage.get(), after.Edits);
    ecs_delete(stage.get(), root.Entity);
    ecs_merge(stage.get());
#if PG_ENABLE_ASSERTS
    ControlledWrite = false;
#endif
    for (const auto ref : change.Entities)
    {
        EntitySerials.erase(ref.Entity);
        Recovering.erase(ref.Entity);
    }
    auto& instance = Instances.at(owner.Slot - 1);
    if (kind == SceneChangeKind::kRetired)
    {
        instance.Root = 0;
        instance.Asset = {};
        instance.Placements.clear();
        instance.Objects.clear();
        instance.Authored.reset();
        if (instance.Generation < std::numeric_limits<std::uint32_t>::max())
        {
            FreeSlots.push_back(owner.Slot);
        }
    }
    else
    {
        EraseObjects(instance, change.Entities);
    }
    return change;
}

std::vector<SceneChange> SceneGraphState::RecoverInheritance() noexcept
{
    TransformView view(*this);
    std::vector<SceneChange> changes;
    for (const auto entity : Recovering)
    {
        if (const auto restored = view.RestoreInheritance(entity); restored)
        {
            changes.push_back({
                .Kind = SceneChangeKind::kRestoredInheritance,
                .Request = {.World = World, .Sequence = 0},
                .Instance = OwningInstance(entity).value_or(SceneInstanceId{}),
                .Entities = {Ref(entity)},
            });
        }
    }
    ApplySpatial(Native, view.Edits);
    return changes;
}
} // namespace pg::scene::detail
