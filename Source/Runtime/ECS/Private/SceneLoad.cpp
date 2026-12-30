#include "SceneGraphState.h"

#include "Content/SceneBuiltinValues.h"
#include "Content/SceneContentUtf8.h"

#include <EcsError.h>
#include <Error.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <flecs.h>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::scene
{
namespace
{
using Reason = ContentIssueReason;

[[nodiscard]] const void* ReadNativeValue(const ecs_world_t* native, ecs_entity_t entity, ecs_id_t component) noexcept
{
    if (component == 0 || !ecs_is_alive(native, component) || ecs_get_type_info(native, component) == nullptr)
    {
        return nullptr;
    }
    return ecs_get_id(native, entity, component);
}

void AddIssue(SceneReport& report, Reason reason, const NodeRecipe* node = nullptr,
              ComponentId component = ComponentId(), FieldId field = FieldId(),
              std::optional<ReferenceTarget> target = std::nullopt, std::string_view path = std::string_view()) noexcept
{
    ContentIssue issue{};
    issue.Reason = reason;
    issue.Document = report.Asset;
    issue.Placements = report.Placements;
    if (node != nullptr)
    {
        issue.SourceAsset = node->SourceAsset;
        issue.Node = node->Key.Node;
        issue.Placements.append_range(node->Key.Placements);
    }
    issue.Component = component;
    issue.Field = field;
    issue.Target = std::move(target);
    issue.Path = path;
    report.Issues.push_back(std::move(issue));
}

[[nodiscard]] bool IsValidKey(const ObjectKey& key) noexcept
{
    return key.Node.IsValid() && std::ranges::all_of(key.Placements, &PlacementId::IsValid);
}

[[nodiscard]] bool IsValidBindingName(std::string_view name) noexcept
{
    return !name.empty() && !name.contains('\0') && detail::IsValidUtf8(name);
}

[[nodiscard]] Status ValidateParents(const detail::PreparedLoad& load, SceneReport& report) noexcept
{
    std::set<const NodeRecipe*> visited;
    for (const auto& [key, node] : load.LocalNodes)
    {
        std::set<const NodeRecipe*> path;
        for (const auto* next = node; next != nullptr && !visited.contains(next);)
        {
            if (!path.insert(next).second)
            {
                AddIssue(report, Reason::kParentCycle, next);
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
            }
            if (!next->Parent)
            {
                break;
            }
            const auto parent = load.LocalNodes.find(*next->Parent);
            if (parent == load.LocalNodes.end())
            {
                AddIssue(report, Reason::kMissingParent, next);
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
            }
            next = parent->second;
        }
        visited.merge(path);
    }
    return {};
}

[[nodiscard]] std::optional<Reason> ValidateField(const FieldRecipe& field, const FieldDescription& schema) noexcept
{
    if (schema.Type != field.Type)
    {
        return Reason::kIncompatibleField;
    }
    switch (schema.Kind)
    {
    case FieldKind::kValue:
    {
        const auto* value = std::get_if<std::string>(&field.Data);
        if (value == nullptr)
        {
            return Reason::kIncompatibleField;
        }
        if (value->contains('\0') || !nlohmann::json::accept(*value))
        {
            return Reason::kInvalidValue;
        }
        break;
    }
    case FieldKind::kResource:
    {
        const auto* resource = std::get_if<ResourceKey>(&field.Data);
        if (resource == nullptr)
        {
            return Reason::kIncompatibleField;
        }
        if (resource->Product)
        {
            const auto& product = *resource->Product;
            if (!resource->Value.empty() || product.Asset == decltype(product.Asset){} || product.Kind.empty() ||
                product.Kind.contains('\0') || !detail::IsValidUtf8(product.Kind) ||
                (product.Load != ResourceLoad::kHard && product.Load != ResourceLoad::kSoft) ||
                (product.Location != ResourceLocation::kLocal && product.Location != ResourceLocation::kExternal))
            {
                return Reason::kInvalidValue;
            }
            break;
        }
        if (resource->Value.empty() || resource->Value.contains('\0') || !detail::IsValidUtf8(resource->Value))
        {
            return Reason::kInvalidValue;
        }
        break;
    }
    case FieldKind::kNullableReference:
    case FieldKind::kRequiredReference:
    {
        const auto* ref = std::get_if<ReferenceRecipe>(&field.Data);
        if (ref == nullptr || ref->Required != (schema.Kind == FieldKind::kRequiredReference) ||
            ref->TargetComponent != schema.TargetComponent)
        {
            return Reason::kIncompatibleField;
        }
        if ((!ref->ExternalBinding.empty() && (ref->Target || !IsValidBindingName(ref->ExternalBinding))) ||
            (ref->Target &&
             (!IsValidKey(ref->Target->Object) || !std::ranges::all_of(ref->Target->Instance, &PlacementId::IsValid))))
        {
            return Reason::kInvalidValue;
        }
        break;
    }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<ReferenceTarget> DescribeTarget(const std::optional<ResolvedTarget>& target)
{
    if (!target)
    {
        return std::nullopt;
    }
    ReferenceTarget location{.TopPlacement = {}, .Object = target->Object};
    if (!target->Instance.empty())
    {
        location.TopPlacement = target->Instance.front();
        location.Object.Placements.insert(location.Object.Placements.begin(), target->Instance.begin() + 1,
                                          target->Instance.end());
    }
    return location;
}

struct BoundInstance
{
    SceneInstanceId Id;
    const detail::InstanceSlot* Slot;
};

using BoundInstances = std::map<std::vector<PlacementId>, BoundInstance>;
using BoundExternals = std::map<std::string_view, const ExternalBinding*, std::less<>>;

[[nodiscard]] std::expected<BoundInstances, Error>
IndexInstances(const detail::SceneGraphState& state, const LoadScene& command, SceneReport& report) noexcept
{
    BoundInstances bound;
    for (const auto& binding : command.Instances)
    {
        if (binding.Placement == command.Recipe.Placement ||
            !std::ranges::all_of(binding.Placement, &PlacementId::IsValid))
        {
            report.BindingTarget = binding.Instance;
            AddIssue(report, Reason::kInvalidIdentity);
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
        }
        const auto* instance = state.FindInstance(binding.Instance);
        if (instance != nullptr && instance->Placements != binding.Placement)
        {
            instance = nullptr;
        }
        if (!bound.try_emplace(binding.Placement, BoundInstance{.Id = binding.Instance, .Slot = instance}).second)
        {
            report.BindingTarget = binding.Instance;
            AddIssue(report, Reason::kDuplicateKey);
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
        }
    }
    return bound;
}

[[nodiscard]] std::expected<BoundExternals, Error> IndexExternals(const LoadScene& command,
                                                                  SceneReport& report) noexcept
{
    BoundExternals bound;
    for (const auto& binding : command.Bindings)
    {
        std::optional<Reason> reason;
        if (!IsValidBindingName(binding.Name) || !IsValidKey(binding.Object))
        {
            reason = Reason::kInvalidValue;
        }
        else if (!bound.try_emplace(binding.Name, &binding).second)
        {
            reason = Reason::kDuplicateKey;
        }
        if (reason)
        {
            report.BindingTarget = binding.Instance;
            const ReferenceTarget target{.TopPlacement = {}, .Object = binding.Object};
            AddIssue(report, *reason, nullptr, ComponentId(), FieldId(), target, binding.Name);
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
        }
    }
    return bound;
}

[[nodiscard]] std::expected<EntityRef, Reason> FindPublished(const detail::SceneGraphState& state,
                                                             const detail::InstanceSlot* instance,
                                                             const ObjectKey& object,
                                                             std::optional<ecs_id_t> required) noexcept
{
    if (instance != nullptr)
    {
        const auto target = instance->Objects.find(object);
        if (target != instance->Objects.end() && state.IsAlive(target->second))
        {
            if (!required || (*required != 0 && (!ecs_is_alive(state.Native, *required) ||
                                                 !ecs_has_id(state.Native, target->second.Entity, *required))))
            {
                return std::unexpected(Reason::kReferenceTypeMismatch);
            }
            return target->second;
        }
    }
    return std::unexpected(Reason::kUnresolvedReference);
}

[[nodiscard]] Status ResolveExternal(const detail::SceneGraphState& state, detail::PreparedInstallation& entry,
                                     const FieldRecipe& field, const ReferenceRecipe& reference,
                                     const BoundExternals& externals, std::optional<ecs_id_t> required,
                                     SceneReport& report) noexcept
{
    const auto found = externals.find(reference.ExternalBinding);
    if (found != externals.end())
    {
        const auto& binding = *found->second;
        const auto target = FindPublished(state, state.FindInstance(binding.Instance), binding.Object, required);
        if (target)
        {
            entry.References.emplace(field.Id, *target);
            return {};
        }
        report.BindingTarget = binding.Instance;
        AddIssue(report, target.error(), entry.Node, entry.Component->Id, field.Id,
                 ReferenceTarget{.TopPlacement = {}, .Object = binding.Object}, binding.Name);
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    if (reference.Required)
    {
        AddIssue(report, Reason::kUnresolvedReference, entry.Node, entry.Component->Id, field.Id, {},
                 reference.ExternalBinding);
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    return {};
}

[[nodiscard]] Status ResolveStatic(const detail::SceneGraphState& state, detail::PreparedInstallation& entry,
                                   const FieldRecipe& field, const ReferenceRecipe& reference,
                                   const std::vector<PlacementId>& placement, const detail::PreparedLoad& load,
                                   const BoundInstances& instances, std::optional<ecs_id_t> required,
                                   SceneReport& report) noexcept
{
    auto reason = Reason::kUnresolvedReference;
    if (reference.Target && reference.Target->Instance == placement)
    {
        const auto& object = reference.Target->Object;
        if (load.PublishedInstance != nullptr)
        {
            const auto target = FindPublished(state, load.PublishedInstance, object, required);
            if (target)
            {
                entry.References.emplace(field.Id, *target);
                return {};
            }
            reason = target.error();
        }
        else if (const auto node = load.LocalNodes.find(object); node != load.LocalNodes.end())
        {
            if (!reference.TargetComponent ||
                std::ranges::contains(node->second->Components, *reference.TargetComponent, &ComponentRecipe::Id))
            {
                entry.References.emplace(field.Id, EntityRef{});
                entry.LocalReferences.emplace_back(field.Id, &object);
                return {};
            }
            reason = Reason::kReferenceTypeMismatch;
        }
    }
    else if (reference.Target)
    {
        const auto instance = instances.find(reference.Target->Instance);
        if (instance != instances.end())
        {
            const auto target = FindPublished(state, instance->second.Slot, reference.Target->Object, required);
            if (target)
            {
                entry.References.emplace(field.Id, *target);
                return {};
            }
            report.BindingTarget = instance->second.Id;
            reason = target.error();
        }
        else if (!reference.Required)
        {
            return {};
        }
    }
    else if (!reference.Required)
    {
        return {};
    }
    AddIssue(report, reason, entry.Node, entry.Component->Id, field.Id, DescribeTarget(reference.Target));
    return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
}

[[nodiscard]] std::size_t AvailableNativeIds(const ecs_world_t* native) noexcept
{
    constexpr auto kMaxId = std::numeric_limits<std::uint32_t>::max();
    const auto maximum = ecs_get_max_id(native);
    const auto entities = ecs_get_entities(native);
    const auto recycled = static_cast<std::size_t>(entities.count - entities.alive_count);
    // flecs 实体索引的 dense 数组使用 i32 计数并保留一个零项。
    const auto denseCapacity =
        static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max() - entities.alive_count - 1);
    return std::min(denseCapacity, static_cast<std::size_t>(kMaxId - maximum) + recycled);
}

template <typename Component>
class PreparedValue final : public PreparedComponent
{
public:
    explicit PreparedValue(Component value) noexcept
        : Value(std::move(value))
    {
    }

    void Install(flecs::entity target, const PublishedEntities& /*entities*/) noexcept override
    {
        target.set(std::move(Value));
    }

private:
    Component Value;
};

class PreparedReferences final : public PreparedComponent
{
public:
    void Install(flecs::entity target, const PublishedEntities& entities) noexcept override
    {
        target.set(SceneReferences{
            .Nullable = entities.Reference(kSceneNullableReferenceField),
            .Required = entities.Reference(kSceneRequiredReferenceField),
        });
    }
};

[[nodiscard]] Result<SceneSpatial> DecodeSpatial(const ComponentRecipe& recipe) noexcept
{
    SceneSpatial value{};
    if (!recipe.Fields.empty())
    {
        const auto affine = detail::ReadSceneAffine(std::get<std::string>(recipe.Fields.front().Data));
        if (!affine)
        {
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
        }
        value.Local = *affine;
    }
    return value;
}

[[nodiscard]] Result<std::unique_ptr<PreparedComponent>>
PrepareSpatial(const ComponentRecipe& recipe, const SceneReadView& /*view*/, SceneReport& /*report*/) noexcept
{
    const auto value = DecodeSpatial(recipe);
    if (!value)
    {
        return std::unexpected(value.error());
    }
    return std::make_unique<PreparedValue<SceneSpatial>>(*value);
}

[[nodiscard]] Result<std::unique_ptr<PreparedComponent>>
PrepareRenderable(const ComponentRecipe& recipe, const SceneReadView& /*view*/, SceneReport& /*report*/) noexcept
{
    const auto mesh = std::ranges::find(recipe.Fields, kSceneMeshField, &FieldRecipe::Id);
    const auto material = std::ranges::find(recipe.Fields, kSceneMaterialField, &FieldRecipe::Id);
    if (mesh == recipe.Fields.end() || material == recipe.Fields.end())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    }
    const auto& meshKey = std::get<ResourceKey>(mesh->Data);
    const auto& materialKey = std::get<ResourceKey>(material->Data);
    if (meshKey.Product.has_value() != materialKey.Product.has_value() ||
        (meshKey.Product && meshKey.Product->Kind != "Mesh") ||
        (materialKey.Product && materialKey.Product->Kind != "Material"))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    }
    return std::make_unique<PreparedValue<SceneRenderable>>(SceneRenderable{
        .Mesh = meshKey,
        .Material = materialKey,
    });
}
} // namespace

namespace detail
{
PreparedLoad::PreparedLoad(SceneReport report) noexcept
    : Report(std::move(report))
{
}

PreparedLoad::~PreparedLoad() noexcept { DiscardInstallations(); }

void PreparedLoad::DiscardInstallations() noexcept
{
    while (!Installations.empty())
    {
        Installations.pop_back();
    }
}

bool SceneGraphState::IsAlive(EntityRef ref) const noexcept
{
    if (ref.World != World || ref.Serial == 0)
    {
        return false;
    }
    const auto issued = EntitySerials.find(ref.Entity);
    return issued != EntitySerials.end() && issued->second == ref.Serial && ecs_is_alive(Native, ref.Entity);
}

void SceneGraphState::RegisterBuiltins(flecs::world& native) noexcept
{
    auto schema = BuiltinSceneSchema();
    Components.Adapters.try_emplace(kSceneSpatialComponent, std::move(schema.at(kSceneSpatialComponent)),
                                    native.component<SceneSpatial>().id(), PrepareSpatial);
    Components.Adapters.try_emplace(kSceneRenderableComponent, std::move(schema.at(kSceneRenderableComponent)),
                                    native.component<SceneRenderable>().id(), PrepareRenderable);
    Components.Adapters.try_emplace(kSceneReferenceComponent, std::move(schema.at(kSceneReferenceComponent)),
                                    native.component<SceneReferences>().id(),
                                    [](const ComponentRecipe&, const SceneReadView&,
                                       SceneReport&) noexcept -> Result<std::unique_ptr<PreparedComponent>>
                                    { return std::make_unique<PreparedReferences>(); });
}

Status SceneGraphState::ValidateBindings(const LoadScene& command, PreparedLoad& load,
                                         SceneReport& report) const noexcept
{
    const auto instances = IndexInstances(*this, command, report);
    if (!instances)
    {
        return std::unexpected(instances.error());
    }
    const auto externals = IndexExternals(command, report);
    if (!externals)
    {
        return std::unexpected(externals.error());
    }

    auto unused = *externals;
    for (auto& entry : load.Installations)
    {
        entry.References.clear();
        entry.LocalReferences.clear();
        const auto nativeId = Components.Adapters.at(entry.Component->Id).NativeId;
        if (!ecs_is_alive(Native, nativeId))
        {
            AddIssue(report, Reason::kUnknownComponent, entry.Node, entry.Component->Id);
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneComponent));
        }
        if (load.PublishedInstance != nullptr)
        {
            const auto owner = FindPublished(*this, load.PublishedInstance, entry.Node->Key, nativeId);
            if (!owner)
            {
                AddIssue(report, owner.error(), entry.Node, entry.Component->Id);
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
            }
            load.Objects.at(entry.Node->Key) = *owner;
        }
        for (const auto& field : entry.Component->Fields)
        {
            const auto* reference = std::get_if<ReferenceRecipe>(&field.Data);
            if (reference == nullptr)
            {
                continue;
            }
            std::optional<ecs_id_t> required{ecs_id_t{0}};
            if (reference->TargetComponent)
            {
                const auto adapter = Components.Adapters.find(*reference->TargetComponent);
                // 只有确实存在目标时才要求其组件在本 World 可用。
                required =
                    adapter == Components.Adapters.end() ? std::nullopt : std::optional{adapter->second.NativeId};
            }
            const auto resolved = reference->ExternalBinding.empty()
                                      ? ResolveStatic(*this, entry, field, *reference, command.Recipe.Placement, load,
                                                      *instances, required, report)
                                      : ResolveExternal(*this, entry, field, *reference, *externals, required, report);
            if (!resolved)
            {
                return resolved;
            }
            unused.erase(reference->ExternalBinding);
        }
    }
    if (!unused.empty())
    {
        const auto& binding = *unused.begin()->second;
        report.BindingTarget = binding.Instance;
        const ReferenceTarget target{.TopPlacement = {}, .Object = binding.Object};
        AddIssue(report, Reason::kInvalidStructure, nullptr, ComponentId(), FieldId(), target, binding.Name);
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }

    if (const auto& anchor = command.Recipe.Anchor)
    {
        const auto instance = instances->find(anchor->Instance);
        if (instance != instances->end())
        {
            const auto result = FindPublished(*this, instance->second.Slot, anchor->Object, 0);
            if (result)
            {
                load.Anchor = *result;
                return {};
            }
            report.BindingTarget = instance->second.Id;
        }
        AddIssue(report, Reason::kUnresolvedReference, nullptr, ComponentId(), FieldId(), DescribeTarget(anchor));
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    return {};
}

Status SceneGraphState::IndexRecipe(const InstanceRecipe& recipe, PreparedLoad& load,
                                    SceneReport& report) const noexcept
{
    const auto invalidRecipe = std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    if (!recipe.Asset.IsValid() || !std::ranges::all_of(recipe.Placement, &PlacementId::IsValid))
    {
        AddIssue(report, Reason::kInvalidIdentity);
        return invalidRecipe;
    }
    for (const auto& node : recipe.Nodes)
    {
        if (!IsValidKey(node.Key) || !node.SourceAsset.IsValid())
        {
            AddIssue(report, Reason::kInvalidIdentity, &node);
            return invalidRecipe;
        }
        if (!load.LocalNodes.try_emplace(node.Key, &node).second)
        {
            AddIssue(report, Reason::kDuplicateKey, &node);
            return invalidRecipe;
        }
        load.Objects.try_emplace(node.Key, EntityRef{});
    }
    if (const auto parents = ValidateParents(load, report); !parents)
    {
        return parents;
    }
    for (const auto& node : recipe.Nodes)
    {
        std::set<ComponentId> components;
        for (const auto& component : node.Components)
        {
            const auto adapter = Components.Adapters.find(component.Id);
            if (adapter == Components.Adapters.end())
            {
                AddIssue(report, Reason::kUnknownComponent, &node, component.Id);
                return invalidRecipe;
            }
            if (!components.insert(component.Id).second)
            {
                AddIssue(report, Reason::kDuplicateKey, &node, component.Id);
                return invalidRecipe;
            }
            std::set<FieldId> fields;
            for (const auto& field : component.Fields)
            {
                const auto schema = adapter->second.Fields.find(field.Id);
                if (schema == adapter->second.Fields.end())
                {
                    AddIssue(report, Reason::kUnknownField, &node, component.Id, field.Id);
                    return invalidRecipe;
                }
                if (!fields.insert(field.Id).second)
                {
                    AddIssue(report, Reason::kDuplicateKey, &node, component.Id, field.Id);
                    return invalidRecipe;
                }
                if (const auto reason = ValidateField(field, schema->second))
                {
                    AddIssue(report, *reason, &node, component.Id, field.Id);
                    return invalidRecipe;
                }
            }
            for (const auto& [field, description] : adapter->second.Fields)
            {
                if (description.MustBePresent && !fields.contains(field))
                {
                    AddIssue(report, Reason::kMissingField, &node, component.Id, field);
                    return invalidRecipe;
                }
            }
            load.Installations.push_back(
                {.Node = &node, .Component = &component, .Value = {}, .References = {}, .LocalReferences = {}});
        }
    }
    return {};
}

std::unique_ptr<PreparedLoad> SceneGraphState::Prepare(const LoadScene& command, SceneReport report,
                                                       const InstanceSlot* published) const noexcept
{
    auto result = std::make_unique<PreparedLoad>(std::move(report));
    result->PublishedInstance = published;
    auto& details = result->Report;
    if (const auto indexed = IndexRecipe(command.Recipe, *result, details); !indexed)
    {
        details.Failure = indexed.error();
        return result;
    }
    if (const auto bound = ValidateBindings(command, *result, details); !bound)
    {
        details.Failure = bound.error();
        return result;
    }
    const SceneReadView view(*this);
    for (auto& entry : result->Installations)
    {
        const auto issues = details.Issues.size();
        auto value = Components.Adapters.at(entry.Component->Id).Prepare(*entry.Component, view, details);
        if (!value || *value == nullptr)
        {
            if (details.Issues.size() == issues)
            {
                AddIssue(details, Reason::kComponentPreparationFailed, entry.Node, entry.Component->Id);
            }
            details.Failure = value ? ecs::MakeEcsError(ecs::EcsError::kInvalidSceneComponent) : value.error();
            result->DiscardInstallations();
            return result;
        }
        entry.Value = std::move(*value);
    }
    return result;
}

Status SceneGraphState::ValidatePrepared(const LoadScene& command, PreparedLoad& prepared,
                                         SceneReport& report) const noexcept
{
    if (const auto bound = ValidateBindings(command, prepared, report); !bound)
    {
        return std::unexpected(bound.error());
    }
    const SceneReadView view(*this);
    for (const auto& entry : prepared.Installations)
    {
        const auto issues = report.Issues.size();
        if (const auto valid = entry.Value->Validate(view, report); !valid)
        {
            if (report.Issues.size() == issues)
            {
                AddIssue(report, Reason::kComponentPreparationFailed, entry.Node, entry.Component->Id);
            }
            return std::unexpected(valid.error());
        }
    }
    return {};
}

Result<SceneChange> SceneGraphState::Commit(const LoadScene& command, PreparedLoad& prepared,
                                            SceneReport& report) noexcept
{
    if (const auto valid = ValidatePrepared(command, prepared, report); !valid)
    {
        return std::unexpected(valid.error());
    }
    const auto remainingSerials = std::numeric_limits<std::uint64_t>::max() - LastEntitySerial;
    if ((FreeSlots.empty() && Instances.size() == std::numeric_limits<std::uint32_t>::max()) ||
        prepared.Objects.size() >= AvailableNativeIds(Native) || prepared.Objects.size() >= remainingSerials)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kSceneLimitExceeded));
    }

    std::uint32_t slot{};
    if (FreeSlots.empty())
    {
        Instances.emplace_back();
        slot = static_cast<std::uint32_t>(Instances.size());
    }
    else
    {
        slot = FreeSlots.back();
        FreeSlots.pop_back();
        ++Instances.at(slot - 1).Generation;
    }

    auto& instance = Instances.at(slot - 1);
    instance.Asset = command.Recipe.Asset;
    instance.Placements = command.Recipe.Placement;
    SceneChange change{
        .Kind = SceneChangeKind::kAdded,
        .Request = report.Request,
        .Instance = {.World = World, .Slot = slot, .Generation = instance.Generation},
        .Entities = {},
    };
    change.Entities.reserve(prepared.Objects.size() + 1);

    // 原生 lifecycle hook 只能处理组件内部状态。业务观察在安全点提交后进行。
    const std::unique_ptr<ecs_world_t, decltype(&ecs_stage_free)> stage(ecs_stage_new(Native), ecs_stage_free);
#if PG_ENABLE_ASSERTS
    ControlledWrite = true;
#endif
    const auto createEntity = [&] noexcept -> EntityRef
    { return {.World = World, .Entity = ecs_new(Native), .Serial = ++LastEntitySerial}; };
    const auto root = createEntity();
    change.Entities.push_back(root);
    for (const auto& node : command.Recipe.Nodes)
    {
        auto& ref = prepared.Objects.at(node.Key);
        ref = createEntity();
        change.Entities.push_back(ref);
    }
    for (const auto& node : command.Recipe.Nodes)
    {
        const auto parent = node.Parent ? prepared.Objects.at(*node.Parent).Entity : root.Entity;
        flecs::entity(stage.get(), prepared.Objects.at(node.Key).Entity).child_of(parent);
    }
    if (prepared.Anchor)
    {
        SceneSpatial spatial;
        spatial.Origin = prepared.Anchor;
        flecs::entity(stage.get(), root.Entity).set(spatial);
    }
    for (auto& entry : prepared.Installations)
    {
        for (const auto& [field, key] : entry.LocalReferences)
        {
            entry.References.at(field) = prepared.Objects.at(*key);
        }
        entry.Value->Install(flecs::entity(stage.get(), prepared.Objects.at(entry.Node->Key).Entity),
                             PublishedEntities(prepared.Objects, entry.References));
    }
    ecs_merge(stage.get());
#if PG_ENABLE_ASSERTS
    ControlledWrite = false;
#endif
    for (const auto ref : change.Entities)
    {
        EntitySerials.try_emplace(ref.Entity, ref.Serial);
    }
    instance.Objects = std::move(prepared.Objects);
    instance.Root = root.Entity;
    if (command.Editable)
    {
        instance.Authored = command.Recipe;
    }
    return change;
}

namespace
{
using PriorNodes = std::map<ObjectKey, const NodeRecipe*>;

[[nodiscard]] const ComponentRecipe* SpatialRecipe(const NodeRecipe& node) noexcept
{
    const auto spatial = std::ranges::find(node.Components, kSceneSpatialComponent, &ComponentRecipe::Id);
    return spatial == node.Components.end() ? nullptr : &*spatial;
}

[[nodiscard]] Status PlanSpatialChange(const NodeRecipe& node, const PriorNodes& prior, EntityRef entity,
                                       const TransformView& before, TransformView& after) noexcept
{
    const auto* candidate = SpatialRecipe(node);
    const auto old = prior.find(node.Key);
    const auto* spatial = entity.Serial == 0 ? nullptr : before.Spatial(entity.Entity);
    if (candidate == nullptr)
    {
        if (spatial == nullptr || (old != prior.end() && SpatialRecipe(*old->second) != nullptr))
        {
            after.HiddenSpatial.insert(entity.Entity);
        }
        return {};
    }
    const auto* oldRecipe = old == prior.end() ? nullptr : SpatialRecipe(*old->second);
    if (oldRecipe != nullptr && spatial != nullptr && *oldRecipe == *candidate)
    {
        return {};
    }
    auto value = DecodeSpatial(*candidate);
    if (!value)
    {
        return std::unexpected(value.error());
    }
    // 保留存活实体的临时空间参照。若新归属会与参照成环，整笔实例更新保持原样。
    if (spatial != nullptr)
    {
        value->Origin = spatial->Origin;
    }
    after.Edits.emplace(
        entity.Entity, SpatialEdit{.Value = *value, .UseWorldSpace = before.State->Recovering.contains(entity.Entity)});
    return {};
}

[[nodiscard]] std::map<ecs_entity_t, EntityRef> RetiredSubtrees(const std::map<ecs_entity_t, EntityRef>& roots,
                                                                const TransformView& after) noexcept
{
    auto retired = roots;
    if (roots.empty())
    {
        return retired;
    }
    for (const auto& [id, serial] : after.State->EntitySerials)
    {
        for (auto ancestor = after.Parent(id); ancestor != 0; ancestor = after.Parent(ancestor))
        {
            if (roots.contains(ancestor))
            {
                retired.try_emplace(id, EntityRef{.World = after.State->World, .Entity = id, .Serial = serial});
                break;
            }
        }
    }
    return retired;
}

[[nodiscard]] Status ValidateUpdatePoses(const InstanceRecipe& recipe, const PreparedLoad& prepared,
                                         const std::map<ecs_entity_t, EntityRef>& retired, const TransformView& before,
                                         const TransformView& after, SceneReport& report) noexcept
{
    for (const auto& node : recipe.Nodes)
    {
        const auto ref = prepared.Objects.at(node.Key);
        if (const auto updated = after.Evaluate(ref.Entity); !updated)
        {
            if (ref.Serial != 0)
            {
                report.Node = ref;
            }
            AddIssue(report, Reason::kComponentPreparationFailed, &node, kSceneSpatialComponent);
            return std::unexpected(updated.error());
        }
    }
    for (const auto& [id, serial] : before.State->EntitySerials)
    {
        if (retired.contains(id) || after.ParentChanges.contains(id))
        {
            continue;
        }
        if (const auto updated = after.Evaluate(id); !updated && before.Evaluate(id))
        {
            report.Node = EntityRef{.World = before.State->World, .Entity = id, .Serial = serial};
            return std::unexpected(updated.error());
        }
    }
    return {};
}
} // namespace

Result<SceneChange> SceneGraphState::Commit(const UpdateScene& command, SceneReport& report) noexcept
{
    const auto* published = FindInstance(command.Instance);
    const auto& input = command.Content;
    const auto& recipe = input.Recipe;
    if (published == nullptr || published->Placements != recipe.Placement)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
    }
    const auto& authored = published->Authored;
    if (!authored)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
    }
    auto& instance = Instances.at(command.Instance.Slot - 1);
    const auto prepared = Prepare(input, report);
    report = std::move(prepared->Report);
    if (report.Failure)
    {
        return std::unexpected(*report.Failure);
    }
    if (const auto valid = ValidatePrepared(input, *prepared, report); !valid)
    {
        return std::unexpected(valid.error());
    }

    PriorNodes prior;
    for (const auto& node : authored->Nodes)
    {
        prior.emplace(node.Key, &node);
    }
    std::map<ecs_entity_t, EntityRef> retiringRoots;
    for (const auto& [key, ref] : instance.Objects)
    {
        if (const auto found = prepared->Objects.find(key); found != prepared->Objects.end() && IsAlive(ref))
        {
            found->second = ref;
        }
        else if (IsAlive(ref))
        {
            retiringRoots.emplace(ref.Entity, ref);
        }
    }
    const auto newNodes = static_cast<std::size_t>(
        std::ranges::count_if(prepared->Objects, [](const auto& entry) { return entry.second.Serial == 0; }));
    if (newNodes > AvailableNativeIds(Native) ||
        newNodes > std::numeric_limits<std::uint64_t>::max() - LastEntitySerial)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kSceneLimitExceeded));
    }

    // 预检使用原生保留的高位 ID 记录新增节点，成功后才分配实体和序列号。
    auto virtualEntity = std::numeric_limits<ecs_entity_t>::max();
    for (auto& [key, ref] : prepared->Objects)
    {
        if (ref.Serial == 0)
        {
            ref.Entity = virtualEntity--;
        }
    }
    const TransformView before(*this);
    TransformView after(*this);
    for (const auto& node : recipe.Nodes)
    {
        const auto ref = prepared->Objects.at(node.Key);
        const auto parent = node.Parent ? prepared->Objects.at(*node.Parent).Entity : instance.Root;
        after.ParentChanges.emplace(ref.Entity, parent);
        if (const auto spatial = PlanSpatialChange(node, prior, ref, before, after); !spatial)
        {
            AddIssue(report, Reason::kComponentPreparationFailed, &node, kSceneSpatialComponent);
            return std::unexpected(spatial.error());
        }
    }
    if (recipe.Anchor || authored->Anchor)
    {
        SceneSpatial spatial;
        spatial.Origin = prepared->Anchor;
        after.Edits.emplace(instance.Root, SpatialEdit{.Value = spatial});
    }
    SceneChange change{
        .Kind = SceneChangeKind::kModified,
        .Request = report.Request,
        .Instance = command.Instance,
        .Entities = {},
    };
    const auto retired = RetiredSubtrees(retiringRoots, after);
    if (const auto planned = PlanDetachment(retired, after, change, report); !planned)
    {
        return std::unexpected(planned.error());
    }
    if (const auto valid = ValidateUpdatePoses(recipe, *prepared, retired, before, after, report); !valid)
    {
        report.FollowerFallbacks.clear();
        return std::unexpected(valid.error());
    }

    const std::unique_ptr<ecs_world_t, decltype(&ecs_stage_free)> stage(ecs_stage_new(Native), ecs_stage_free);
#if PG_ENABLE_ASSERTS
    ControlledWrite = true;
#endif
    for (auto& [key, ref] : prepared->Objects)
    {
        if (ref.Serial == 0)
        {
            auto spatial = after.Edits.extract(ref.Entity);
            ref = EntityRef{.World = World, .Entity = ecs_new(Native), .Serial = ++LastEntitySerial};
            if (!spatial.empty())
            {
                spatial.key() = ref.Entity;
                after.Edits.insert(std::move(spatial));
            }
        }
        change.Entities.push_back(ref);
    }
    std::vector<std::pair<ecs_entity_t, ecs_entity_t>> parents;
    for (const auto& node : recipe.Nodes)
    {
        const auto entity = prepared->Objects.at(node.Key).Entity;
        const auto parent = node.Parent ? prepared->Objects.at(*node.Parent).Entity : instance.Root;
        const auto oldParent = before.Parent(entity);
        if (oldParent != parent)
        {
            if (oldParent != 0)
            {
                // flecs 聚合头公开关系常量。
                // NOLINTNEXTLINE(misc-include-cleaner)
                flecs::entity(stage.get(), entity).remove(flecs::ChildOf, oldParent);
            }
            parents.emplace_back(entity, parent);
        }
        if (const auto old = prior.find(node.Key); old != prior.end())
        {
            for (const auto& component : old->second->Components)
            {
                if (std::ranges::find(node.Components, component.Id, &ComponentRecipe::Id) == node.Components.end())
                {
                    flecs::entity(stage.get(), entity).remove(Components.Adapters.at(component.Id).NativeId);
                    if (component.Id == kSceneSpatialComponent)
                    {
                        Recovering.erase(entity);
                    }
                }
            }
        }
    }
    for (const auto& [entity, parent] : parents)
    {
        flecs::entity(stage.get(), entity).child_of(parent);
    }
    ApplySpatial(stage.get(), after.Edits);
    for (auto& entry : prepared->Installations)
    {
        if (entry.Component->Id == kSceneSpatialComponent)
        {
            continue;
        }
        const auto ref = prepared->Objects.at(entry.Node->Key);
        const auto nativeId = Components.Adapters.at(entry.Component->Id).NativeId;
        const auto old = prior.find(entry.Node->Key);
        if (old != prior.end() && ecs_has_id(Native, ref.Entity, nativeId) &&
            std::ranges::find(old->second->Components, *entry.Component) != old->second->Components.end() &&
            std::ranges::none_of(entry.Component->Fields, [](const FieldRecipe& field)
                                 { return std::holds_alternative<ReferenceRecipe>(field.Data); }))
        {
            continue;
        }
        for (const auto& [field, key] : entry.LocalReferences)
        {
            entry.References.at(field) = prepared->Objects.at(*key);
        }
        entry.Value->Install(flecs::entity(stage.get(), ref.Entity),
                             PublishedEntities(prepared->Objects, entry.References));
    }
    for (const auto& [id, ref] : retiringRoots)
    {
        if (!retired.contains(after.Parent(id)))
        {
            ecs_delete(stage.get(), ref.Entity);
        }
    }
    ecs_merge(stage.get());
#if PG_ENABLE_ASSERTS
    ControlledWrite = false;
#endif
    for (const auto& [id, ref] : retired)
    {
        EntitySerials.erase(id);
        Recovering.erase(id);
    }
    for (const auto ref : change.Entities)
    {
        EntitySerials.try_emplace(ref.Entity, ref.Serial);
    }
    instance.Objects = std::move(prepared->Objects);
    instance.Asset = recipe.Asset;
    instance.Authored = recipe;
    return change;
}

namespace
{
[[nodiscard]] Result<LoadScene> SelectReferenceBindings(const BindSceneReferences& command,
                                                        SceneReport& report) noexcept
{
    const auto& content = command.Content;
    LoadScene input{
        .Recipe = {.Placement = content.Recipe.Placement, .Asset = content.Recipe.Asset, .Anchor = {}, .Nodes = {}},
    };
    auto pending = command.Components;
    std::set<std::vector<PlacementId>> placements;
    std::set<std::string_view> externalNames;
    for (const auto& node : content.Recipe.Nodes)
    {
        const auto first = command.Components.lower_bound({node.Key, ComponentId{}});
        if (first == command.Components.end() || first->first != node.Key)
        {
            continue;
        }
        NodeRecipe chosen{.Key = node.Key, .SourceAsset = node.SourceAsset, .Name = {}, .Parent = {}, .Components = {}};
        for (const auto& component : node.Components)
        {
            const std::pair key{node.Key, component.Id};
            if (!command.Components.contains(key))
            {
                continue;
            }
            pending.erase(key);
            bool canBind{};
            for (const auto& field : component.Fields)
            {
                if (const auto* reference = std::get_if<ReferenceRecipe>(&field.Data))
                {
                    if (!reference->ExternalBinding.empty())
                    {
                        externalNames.insert(reference->ExternalBinding);
                    }
                    else if (reference->Target && reference->Target->Instance != input.Recipe.Placement)
                    {
                        placements.insert(reference->Target->Instance);
                        canBind = canBind || !reference->Required;
                    }
                }
            }
            if (!canBind)
            {
                AddIssue(report, Reason::kInvalidStructure, &node, component.Id);
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
            }
            chosen.Components.push_back(component);
        }
        if (!chosen.Components.empty())
        {
            input.Recipe.Nodes.push_back(std::move(chosen));
        }
    }
    if (!pending.empty())
    {
        AddIssue(report, Reason::kInvalidStructure, nullptr, pending.begin()->second);
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    std::ranges::copy_if(content.Instances, std::back_inserter(input.Instances),
                         [&](const InstanceBinding& binding) { return placements.contains(binding.Placement); });
    std::ranges::copy_if(content.Bindings, std::back_inserter(input.Bindings),
                         [&](const ExternalBinding& binding) { return externalNames.contains(binding.Name); });
    return input;
}
} // namespace

// 通过 Native 修改已发布实体。
// NOLINTNEXTLINE(readability-make-member-function-const)
Result<SceneChange> SceneGraphState::Commit(const BindSceneReferences& command, SceneReport& report) noexcept
{
    const auto* instance = FindInstance(command.Instance);
    const auto& recipe = command.Content.Recipe;
    if (instance == nullptr || instance->Asset != recipe.Asset || instance->Placements != recipe.Placement)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
    }
    const auto input = SelectReferenceBindings(command, report);
    if (!input)
    {
        return std::unexpected(input.error());
    }
    const auto prepared = Prepare(*input, report, instance);
    report = std::move(prepared->Report);
    if (report.Failure)
    {
        return std::unexpected(*report.Failure);
    }
    if (const auto valid = ValidatePrepared(*input, *prepared, report); !valid)
    {
        return std::unexpected(valid.error());
    }
    SceneChange change{
        .Kind = SceneChangeKind::kModified,
        .Request = report.Request,
        .Instance = command.Instance,
        .Entities = {},
    };
    std::set<EntityRef> affected;
    const std::unique_ptr<ecs_world_t, decltype(&ecs_stage_free)> stage(ecs_stage_new(Native), ecs_stage_free);
    for (const auto& entry : prepared->Installations)
    {
        const auto ref = prepared->Objects.at(entry.Node->Key);
        entry.Value->Install(flecs::entity(stage.get(), ref.Entity),
                             PublishedEntities(instance->Objects, entry.References));
        affected.insert(ref);
    }
    ecs_merge(stage.get());
    change.Entities.assign(affected.begin(), affected.end());
    return change;
}
} // namespace detail

SceneReadView::SceneReadView(const detail::SceneGraphState& state) noexcept
    : State(state)
{
}

const void* SceneReadView::Read(EntityRef entity, ecs_id_t component) const noexcept
{
    return State.IsAlive(entity) ? ReadNativeValue(State.Native, entity.Entity, component) : nullptr;
}

const void* SceneReadView::ReadSingleton(ecs_id_t component) const noexcept
{
    return ReadNativeValue(State.Native, component, component);
}

PublishedEntities::PublishedEntities(const std::map<ObjectKey, EntityRef>& objects,
                                     const std::map<FieldId, EntityRef>& references) noexcept
    : Objects(objects)
    , References(references)
{
}

std::optional<EntityRef> PublishedEntities::Find(const ObjectKey& key) const noexcept
{
    const auto found = Objects.find(key);
    return found == Objects.end() ? std::nullopt : std::optional{found->second};
}

std::optional<EntityRef> PublishedEntities::Reference(FieldId field) const noexcept
{
    const auto found = References.find(field);
    return found == References.end() ? std::nullopt : std::optional{found->second};
}

Status SceneGraph::RegisterComponent(ComponentId id, SceneComponentAdapter adapter) noexcept
{
    if (const auto safe = CheckSafePoint(); !safe)
    {
        return safe;
    }
    auto& adapters = Data->Components.Adapters;
    // NOLINTNEXTLINE(misc-include-cleaner) flecs.h 提供未标注重导出的 ecs_id。
    const auto componentType = ecs_id(EcsComponent);
    if (!id.IsValid() || adapter.NativeId == 0 || !ecs_is_alive(Data->Native, adapter.NativeId) ||
        !ecs_has_id(Data->Native, adapter.NativeId, componentType) || !adapter.Prepare ||
        std::ranges::any_of(adapters, [&](const auto& entry) { return entry.second.NativeId == adapter.NativeId; }) ||
        std::ranges::any_of(adapter.Fields,
                            [](const auto& field) { return !field.first.IsValid() || !field.second.Type.IsValid(); }) ||
        !adapters.try_emplace(id, std::move(adapter)).second)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneComponent));
    }
    return {};
}

Result<EntityRef> SceneGraph::Find(SceneInstanceId instance, const ObjectKey& key) const noexcept
{
    const auto* found = Data->FindInstance(instance);
    if (found == nullptr)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
    }
    const auto object = found->Objects.find(key);
    if (object == found->Objects.end() || !Data->IsAlive(object->second))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kSceneObjectNotFound));
    }
    return object->second;
}

Result<flecs::entity> SceneGraph::Resolve(EntityRef ref) const noexcept
{
    if (!Data->IsAlive(ref))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef));
    }
    return flecs::entity(Data->Native, ref.Entity);
}
} // namespace pg::scene
