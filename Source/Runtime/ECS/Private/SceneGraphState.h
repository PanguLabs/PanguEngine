#pragma once

#include <SceneComponentBinding.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <atomic>
#include <cstdint>
#include <deque>
#include <flecs.h>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace pg::scene::detail
{
enum class RequestPhase : std::uint8_t
{
    kQueued,
    kExecuting,
    kCompleted,
    kCanceled,
};

struct RequestState
{
    RequestState(module::ScopeAdmission admission, SceneReport cancellationReport) noexcept;
    [[nodiscard]] bool TryStart() noexcept;
    void Complete(OutcomeKind kind, SceneReport report, std::optional<SceneInstanceId> created = {},
                  std::optional<ResidencyId> residency = {}) noexcept;
    void Cancel() noexcept;
    [[nodiscard]] std::optional<CommandOutcome> Poll() const noexcept;

    const module::ScopeAdmission Admission;
    const CommandOutcome Cancellation;
    CommandOutcome Outcome;
    mutable std::atomic<RequestPhase> Phase{RequestPhase::kQueued};
};

struct ListenerSlot
{
    std::shared_ptr<SceneListener> Listener;
};

struct SceneComponentRegistry
{
    std::map<ComponentId, SceneComponentAdapter> Adapters;
};

struct PreparedInstallation
{
    const NodeRecipe* Node;
    const ComponentRecipe* Component;
    std::unique_ptr<PreparedComponent> Value;
    std::map<FieldId, EntityRef> References;
    std::vector<std::pair<FieldId, const ObjectKey*>> LocalReferences;
};

struct InstanceSlot;

struct PreparedLoad
{
    explicit PreparedLoad(SceneReport report) noexcept;
    ~PreparedLoad() noexcept;
    PreparedLoad(const PreparedLoad&) = delete;
    PreparedLoad& operator=(const PreparedLoad&) = delete;
    PreparedLoad(PreparedLoad&&) = delete;
    PreparedLoad& operator=(PreparedLoad&&) = delete;
    void DiscardInstallations() noexcept;

    SceneReport Report;
    std::map<ObjectKey, const NodeRecipe*> LocalNodes;
    std::map<ObjectKey, EntityRef> Objects;
    std::vector<PreparedInstallation> Installations;
    std::optional<EntityRef> Anchor;
    const InstanceSlot* PublishedInstance{};
};

struct PendingRequest
{
    SceneCommand Command;
    std::shared_ptr<RequestState> Receipt;
    std::unique_ptr<PreparedLoad> Preparation;
};

struct InstanceSlot
{
    std::uint32_t Generation{1};
    ecs_entity_t Root{};
    AssetId Asset;
    std::vector<PlacementId> Placements;
    std::map<ObjectKey, EntityRef> Objects;
    std::optional<InstanceRecipe> Authored;
};

struct Residency
{
    SceneInstanceId Instance;
    std::string Owner;
};

struct SpatialEdit
{
    SceneSpatial Value;
    bool UseWorldSpace{};
};

// 在 flecs 已发布数据上覆盖本次请求参与预检的状态。
struct TransformView
{
    explicit TransformView(const SceneGraphState& state) noexcept;

    [[nodiscard]] ecs_entity_t Parent(ecs_entity_t entity) const noexcept;
    [[nodiscard]] const SceneSpatial* Spatial(ecs_entity_t entity) const noexcept;
    [[nodiscard]] Result<ecs_entity_t> Dependency(ecs_entity_t entity) const noexcept;
    [[nodiscard]] Result<std::vector<ecs_entity_t>> Path(ecs_entity_t entity) const noexcept;
    [[nodiscard]] Result<AffineTransform>
    Evaluate(ecs_entity_t entity, const std::map<ecs_entity_t, AffineTransform>& fixed = {}) const noexcept;
    [[nodiscard]] Status RestoreInheritance(ecs_entity_t entity) noexcept;

    const SceneGraphState* State;
    std::map<ecs_entity_t, ecs_entity_t> ParentChanges;
    std::map<ecs_entity_t, SpatialEdit> Edits;
    std::set<ecs_entity_t> HiddenSpatial;
};

[[nodiscard]] Result<AffineTransform> SolveLocal(const AffineTransform& parent, const AffineTransform& world,
                                                 const AffineTransform& preferred) noexcept;

struct SceneGraphState
{
    SceneGraphState(module::ScopeHandle world, ecs_world_t* native, SceneComponentRegistry& components) noexcept;
    ~SceneGraphState() noexcept;
    SceneGraphState(const SceneGraphState&) = delete;
    SceneGraphState& operator=(const SceneGraphState&) = delete;
    SceneGraphState(SceneGraphState&&) = delete;
    SceneGraphState& operator=(SceneGraphState&&) = delete;

    [[nodiscard]] SceneReport Describe(const SceneCommand& command, RequestId request) const noexcept;
    [[nodiscard]] const InstanceSlot* FindInstance(SceneInstanceId instance) const noexcept;
    [[nodiscard]] std::optional<SceneInstanceId> OwningInstance(ecs_entity_t entity) const noexcept;
    [[nodiscard]] EntityRef Ref(ecs_entity_t entity) const noexcept;
    [[nodiscard]] bool IsAlive(EntityRef ref) const noexcept;
    void RegisterBuiltins(flecs::world& native) noexcept;
    [[nodiscard]] std::unique_ptr<PreparedLoad> Prepare(const LoadScene& command, SceneReport report,
                                                        const InstanceSlot* published = nullptr) const noexcept;
    [[nodiscard]] Status IndexRecipe(const InstanceRecipe& recipe, PreparedLoad& load,
                                     SceneReport& report) const noexcept;
    [[nodiscard]] Status ValidateBindings(const LoadScene& command, PreparedLoad& load,
                                          SceneReport& report) const noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const LoadScene& command, PreparedLoad& prepared,
                                             SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const UpdateScene& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const BindSceneReferences& command, SceneReport& report) noexcept;
    [[nodiscard]] Status ValidatePrepared(const LoadScene& command, PreparedLoad& prepared,
                                          SceneReport& report) const noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const Unload& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const Reparent& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const Transfer& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const Attach& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const Detach& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Commit(const Destroy& command, SceneReport& report) noexcept;
    [[nodiscard]] Result<ResidencyId> Commit(const Retain& command, SceneReport& report) noexcept;
    [[nodiscard]] Status Commit(const Release& command, SceneReport& report) noexcept;
    [[nodiscard]] std::vector<SceneChange> RecoverInheritance() noexcept;
    void ApplySpatial(ecs_world_t* destination, const std::map<ecs_entity_t, SpatialEdit>& edits) noexcept;
    [[nodiscard]] Status PlanDetachment(const std::map<ecs_entity_t, EntityRef>& retired, TransformView& after,
                                        SceneChange& change, SceneReport& report) const noexcept;

    [[nodiscard]] Result<SceneChange> Move(EntityRef node, EntityRef parent, bool transfer,
                                           SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> ChangeOrigin(EntityRef node, std::optional<EntityRef> origin,
                                                   const std::optional<AffineTransform>& local,
                                                   SceneReport& report) noexcept;
    [[nodiscard]] Result<SceneChange> Remove(EntityRef root, SceneInstanceId owner, SceneChangeKind kind,
                                             SceneReport& report) noexcept;

    const module::ScopeHandle World;
    ecs_world_t* const Native;
    SceneComponentRegistry& Components;
    module::ScopeAdmission Admission;
    std::deque<std::shared_ptr<PendingRequest>> Pending;
    std::vector<std::shared_ptr<ListenerSlot>> Listeners;
    std::vector<InstanceSlot> Instances;
    std::vector<std::uint32_t> FreeSlots;
    std::uint64_t LastRequest{};
    std::uint64_t LastEntitySerial{};
    std::map<ecs_entity_t, std::uint64_t> EntitySerials;
    std::map<ResidencyId, Residency> Residencies;
    std::set<ecs_entity_t> Recovering;
    bool Stopping{};

#if PG_ENABLE_ASSERTS
    ecs_entity_t ChildOfObserver{};
    bool ControlledWrite{};
#endif
};
} // namespace pg::scene::detail
