#include <SceneGraph.h>

#include "SceneBindingGroups.h"
#include "SceneGraphState.h"

#include <Check.h>
#include <EcsError.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <flecs.h>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace pg::scene
{
Status LoadSceneRecipe(SceneGraph& graph, const SceneRecipe& recipe, std::vector<InstanceBinding>& published,
                       SceneReport& report, std::span<const SceneExternalBindings> externals) noexcept
{
    published.clear();
    report = {};
    if (!recipe.Instances.empty())
    {
        report.Asset = recipe.Instances.front().Asset;
    }
    const auto selected = detail::IndexExternalBindingGroups(recipe.Instances, externals);
    if (!selected)
    {
        report.Placements = selected.error()->Placement;
        report.Failure = ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding);
        return std::unexpected(*report.Failure);
    }
    published.reserve(recipe.Instances.size());
    for (const auto& instance : recipe.Instances)
    {
        const auto bindings = selected->find(instance.Placement);
        auto outcome = graph.CommitAtSafePoint(LoadScene{
            .Recipe = instance,
            .Bindings = bindings == selected->end() ? std::vector<ExternalBinding>{} : *bindings->second,
            .Instances = published,
        });
        if (!outcome)
        {
            report.Failure = outcome.error();
            return std::unexpected(outcome.error());
        }
        report = std::move(outcome->Report);
        if (!outcome->Instance)
        {
            return std::unexpected(report.Failure.value_or(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance)));
        }
        published.push_back({.Placement = instance.Placement, .Instance = *outcome->Instance});
    }
    return BindSceneRecipeReferences(graph, recipe.Instances, published, report, externals);
}

Status BindSceneRecipeReferences(SceneGraph& graph, std::span<const InstanceRecipe> recipe,
                                 std::span<const InstanceBinding> published, SceneReport& report,
                                 std::span<const SceneExternalBindings> externals) noexcept
{
    struct PublishedMember
    {
        SceneInstanceId Instance;
        std::size_t Order{};
    };
    std::map<std::vector<PlacementId>, PublishedMember> positions;
    std::size_t order{};
    for (const auto& instance : published)
    {
        positions.try_emplace(instance.Placement, PublishedMember{.Instance = instance.Instance, .Order = order++});
    }
    for (const auto& member : recipe)
    {
        const auto start = positions.find(member.Placement);
        if (start == positions.end())
        {
            continue;
        }
        const auto isLate = [&](const FieldRecipe& field)
        {
            const auto* ref = std::get_if<ReferenceRecipe>(&field.Data);
            if (ref == nullptr || ref->Required || !ref->ExternalBinding.empty() || !ref->Target)
            {
                return false;
            }
            const auto target = positions.find(ref->Target->Instance);
            return target != positions.end() && target->second.Order > start->second.Order &&
                   graph.Find(target->second.Instance, ref->Target->Object).has_value();
        };
        std::set<std::pair<ObjectKey, ComponentId>> components;
        for (const auto& node : member.Nodes)
        {
            for (const auto& component : node.Components)
            {
                if (std::ranges::any_of(component.Fields, isLate))
                {
                    components.emplace(node.Key, component.Id);
                }
            }
        }
        if (components.empty())
        {
            continue;
        }
        const auto bindings = std::ranges::find(externals, member.Placement, &SceneExternalBindings::Placement);
        std::vector<InstanceBinding> others;
        others.reserve(published.size() - 1);
        for (const auto& instance : published)
        {
            if (instance.Placement != member.Placement)
            {
                others.push_back(instance);
            }
        }
        auto outcome = graph.CommitAtSafePoint(BindSceneReferences{
            .Instance = start->second.Instance,
            .Content =
                {
                    .Recipe = member,
                    .Bindings = bindings == externals.end() ? std::vector<ExternalBinding>{} : bindings->Bindings,
                    .Instances = std::move(others),
                },
            .Components = std::move(components),
        });
        if (!outcome)
        {
            report.Failure = outcome.error();
            return std::unexpected(outcome.error());
        }
        if (outcome->Kind != OutcomeKind::kSucceeded)
        {
            report = std::move(outcome->Report);
            return std::unexpected(report.Failure.value_or(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding)));
        }
    }
    return {};
}

namespace detail
{
RequestState::RequestState(module::ScopeAdmission admission, SceneReport cancellationReport) noexcept
    : Admission(std::move(admission))
    , Cancellation{
          .Kind = OutcomeKind::kCanceled,
          .Request = cancellationReport.Request,
          .Instance = {},
          .Report = std::move(cancellationReport),
      }
{
}

bool RequestState::TryStart() noexcept
{
    auto expected = RequestPhase::kQueued;
    if (!Phase.compare_exchange_strong(expected, RequestPhase::kExecuting, std::memory_order_acq_rel))
    {
        return false;
    }
    if (!Admission.IsAccepting())
    {
        Cancel();
        return false;
    }
    return true;
}

void RequestState::Complete(OutcomeKind kind, SceneReport report, std::optional<SceneInstanceId> created,
                            std::optional<ResidencyId> residency) noexcept
{
    PG_ASSERT(Phase.load(std::memory_order_relaxed) == RequestPhase::kExecuting, "只有正在执行的场景请求可以完成");
    Outcome = {
        .Kind = kind,
        .Request = Cancellation.Request,
        .Instance = created,
        .Report = std::move(report),
        .Residency = residency,
    };
    Phase.store(RequestPhase::kCompleted, std::memory_order_release);
}

void RequestState::Cancel() noexcept { Phase.store(RequestPhase::kCanceled, std::memory_order_release); }

std::optional<CommandOutcome> RequestState::Poll() const noexcept
{
    auto phase = Phase.load(std::memory_order_acquire);
    // Scope 关门后可直接确定排队请求的结果。与出队争用同一个状态，取消一旦可见就不可逆。
    if (phase == RequestPhase::kQueued && !Admission.IsAccepting() &&
        Phase.compare_exchange_strong(phase, RequestPhase::kCanceled, std::memory_order_acq_rel))
    {
        return Cancellation;
    }
    if (phase == RequestPhase::kCompleted)
    {
        return Outcome;
    }
    if (phase == RequestPhase::kCanceled)
    {
        return Cancellation;
    }
    return std::nullopt;
}

SceneGraphState::SceneGraphState(module::ScopeHandle world, ecs_world_t* native,
                                 SceneComponentRegistry& components) noexcept
    : World(world)
    , Native(native)
    , Components(components)
{
#if PG_ENABLE_ASSERTS
    ecs_observer_desc_t desc{};
    // NOLINTNEXTLINE(misc-include-cleaner) flecs.h 提供未标注重导出的 ecs_pair。
    desc.query.terms[0].id = ecs_pair(EcsChildOf, EcsWildcard);
    desc.query.flags = EcsQueryMatchDisabled | EcsQueryMatchPrefab;
    desc.events[0] = EcsOnAdd;
    desc.events[1] = EcsOnRemove;
    desc.ctx = this;
    desc.callback = [](ecs_iter_t* it) noexcept
    {
        const auto& data = *static_cast<const SceneGraphState*>(it->ctx);
        if (data.ControlledWrite)
        {
            return;
        }
        for (const auto entity : std::span{it->entities, static_cast<std::size_t>(it->count)})
        {
            PG_ASSERT(!data.EntitySerials.contains(entity), "SceneGraph 托管实体的 ChildOf 只能通过场景请求修改");
        }
    };
    ChildOfObserver = ecs_observer_init(Native, &desc);
#endif
}

SceneGraphState::~SceneGraphState() noexcept
{
#if PG_ENABLE_ASSERTS
    ecs_delete(Native, ChildOfObserver);
#endif
    for (const auto& instance : Instances)
    {
        if (instance.Root != 0 && ecs_is_alive(Native, instance.Root))
        {
            ecs_delete(Native, instance.Root);
        }
    }
}

SceneReport SceneGraphState::Describe(const SceneCommand& command, RequestId request) const noexcept
{
    SceneReport report{};
    report.World = World;
    report.Request = request;
    std::visit(
        [&](const auto& input)
        {
            using Command = std::remove_cvref_t<decltype(input)>;
            if constexpr (std::is_same_v<Command, LoadScene>)
            {
                report.Asset = input.Recipe.Asset;
                report.Placements = input.Recipe.Placement;
            }
            else if constexpr (std::is_same_v<Command, UpdateScene> || std::is_same_v<Command, BindSceneReferences>)
            {
                report.Instance = input.Instance;
                report.Asset = input.Content.Recipe.Asset;
                report.Placements = input.Content.Recipe.Placement;
            }
            else if constexpr (std::is_same_v<Command, Unload> || std::is_same_v<Command, Retain>)
            {
                report.Instance = input.Instance;
            }
            else if constexpr (std::is_same_v<Command, Release>)
            {
                const auto retained = Residencies.find(input.Id);
                if (retained != Residencies.end())
                {
                    report.Instance = retained->second.Instance;
                }
            }
            else if constexpr (std::is_same_v<Command, Transfer>)
            {
                report.Node = input.Root;
                report.Target = input.NewParent;
            }
            else
            {
                report.Node = input.Node;
                if constexpr (std::is_same_v<Command, Reparent>)
                {
                    report.Target = input.Parent;
                }
                else if constexpr (std::is_same_v<Command, Attach>)
                {
                    report.Target = input.Origin;
                }
            }
        },
        command);
    if (report.Node && IsAlive(*report.Node))
    {
        report.Instance = OwningInstance(report.Node->Entity);
    }
    if (report.Instance)
    {
        if (const auto* instance = FindInstance(*report.Instance))
        {
            report.Asset = instance->Asset;
            report.Placements = instance->Placements;
        }
    }
    return report;
}

const InstanceSlot* SceneGraphState::FindInstance(SceneInstanceId instance) const noexcept
{
    if (instance.World != World || instance.Slot == 0 || instance.Slot > Instances.size())
    {
        return nullptr;
    }
    const auto& slot = Instances.at(instance.Slot - 1);
    if (slot.Generation != instance.Generation || slot.Root == 0 || !ecs_is_alive(Native, slot.Root))
    {
        return nullptr;
    }
    return &slot;
}

} // namespace detail

RequestReceipt::RequestReceipt(std::shared_ptr<const detail::RequestState> state) noexcept
    : State(std::move(state))
{
}

RequestId RequestReceipt::Id() const noexcept { return State ? State->Cancellation.Request : RequestId{}; }

std::optional<CommandOutcome> RequestReceipt::Poll() const noexcept { return State ? State->Poll() : std::nullopt; }

Subscription::Subscription(const std::shared_ptr<detail::ListenerSlot>& slot) noexcept
    : Slot(slot)
{
}

Subscription::~Subscription() noexcept { Reset(); }
Subscription::Subscription(Subscription&& other) noexcept = default;

Subscription& Subscription::operator=(Subscription&& other) noexcept
{
    if (this != &other)
    {
        // 先安装新订阅，再释放原回调，避免析构重入时覆盖其中的操作。
        const Subscription previous(std::move(*this));
        Slot = std::move(other.Slot);
    }
    return *this;
}

void Subscription::Reset() noexcept
{
    if (const auto slot = std::exchange(Slot, {}).lock())
    {
        // 捕获值的析构可以再次进入订阅接口。
        const auto listener = std::exchange(slot->Listener, {});
    }
}

SceneGraph::SceneGraph(module::ScopeHandle world, flecs::world& native,
                       detail::SceneComponentRegistry& components) noexcept
    : Data(std::make_unique<detail::SceneGraphState>(world, native.c_ptr(), components))
{
    Data->RegisterBuiltins(native);
}

SceneGraph::~SceneGraph() noexcept { Retire(); }

void SceneGraph::SetAdmission(module::ScopeAdmission admission) noexcept { Data->Admission = std::move(admission); }

Status SceneGraph::CheckAdmission() const noexcept
{
    if (Data->Stopping || !Data->Admission.IsAccepting())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kWorldStopping));
    }
    return {};
}

Status SceneGraph::CheckSafePoint() const noexcept
{
    if (const auto admission = CheckAdmission(); !admission)
    {
        return admission;
    }
    if (Progressing || Flushing || Preparing || ecs_stage_is_readonly(Data->Native))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kUnsafeScenePoint));
    }
    return {};
}

Result<RequestReceipt> SceneGraph::Submit(SceneCommand command) noexcept
{
    if (const auto admission = CheckAdmission(); !admission)
    {
        return std::unexpected(admission.error());
    }
    if (Data->LastRequest == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kSceneLimitExceeded));
    }
    auto canceled = Data->Describe(command, {.World = Data->World, .Sequence = ++Data->LastRequest});
    canceled.Failure = ecs::MakeEcsError(ecs::EcsError::kWorldStopping);
    auto receipt = std::make_shared<detail::RequestState>(Data->Admission, std::move(canceled));
    const auto request = std::make_shared<detail::PendingRequest>(detail::PendingRequest{
        .Command = std::move(command),
        .Receipt = receipt,
        .Preparation = {},
    });
    const bool hasPredecessor = !Data->Pending.empty();
    Data->Pending.push_back(request);
    if (const auto* load = std::get_if<LoadScene>(&request->Command); load != nullptr && CheckSafePoint())
    {
        Preparing = true;
        auto preparation = Data->Prepare(*load, Data->Describe(request->Command, receipt->Cancellation.Request));
        Preparing = false;
        // 前序请求可能让原先不可用的依赖准备成功。
        if (!hasPredecessor || !preparation->Report.Failure)
        {
            request->Preparation = std::move(preparation);
        }
    }
    return RequestReceipt(std::move(receipt));
}

Result<CommandOutcome> SceneGraph::CommitAtSafePoint(SceneCommand command) noexcept
{
    if (const auto safe = CheckSafePoint(); !safe)
    {
        return std::unexpected(safe.error());
    }
    const auto receipt = Submit(std::move(command));
    if (!receipt)
    {
        return std::unexpected(receipt.error());
    }
    FlushPending();
    if (auto outcome = receipt->Poll())
    {
        return std::move(*outcome);
    }
    return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kWorldStopping));
}

Status SceneGraph::Flush() noexcept
{
    if (const auto safe = CheckSafePoint(); !safe)
    {
        return safe;
    }
    FlushPending();
    return {};
}

void SceneGraph::FlushPending() noexcept
{
    Flushing = true;
    const auto pending = Data->Pending.size();
    for (const auto& change : Data->RecoverInheritance())
    {
        Dispatch(change);
    }
    for (std::size_t index = 0; index < pending && CheckAdmission(); ++index)
    {
        const auto request = std::move(Data->Pending.front());
        Data->Pending.pop_front();
        if (!request->Receipt->TryStart())
        {
            continue;
        }
        auto report = Data->Describe(request->Command, request->Receipt->Cancellation.Request);
        std::optional<ResidencyId> residency;
        const auto change = std::visit(
            [&](const auto& command) -> Result<std::optional<SceneChange>>
            {
                using Command = std::remove_cvref_t<decltype(command)>;
                if constexpr (std::is_same_v<Command, LoadScene>)
                {
                    if (!request->Preparation)
                    {
                        request->Preparation = Data->Prepare(command, report);
                    }
                    auto& prepared = *request->Preparation;
                    report.Issues = std::move(prepared.Report.Issues);
                    report.BindingTarget = prepared.Report.BindingTarget;
                    if (prepared.Report.Failure)
                    {
                        return std::unexpected(*prepared.Report.Failure);
                    }
                    return Data->Commit(command, prepared, report);
                }
                else if constexpr (std::is_same_v<Command, Retain>)
                {
                    const auto retained = Data->Commit(command, report);
                    if (!retained)
                    {
                        return std::unexpected(retained.error());
                    }
                    residency = *retained;
                    return std::nullopt;
                }
                else if constexpr (std::is_same_v<Command, Release>)
                {
                    const auto released = Data->Commit(command, report);
                    if (!released)
                    {
                        return std::unexpected(released.error());
                    }
                    return std::nullopt;
                }
                else
                {
                    return Data->Commit(command, report);
                }
            },
            request->Command);
        if (!change)
        {
            report.Failure = change.error();
            // 在结果可读前逆序回收准备阶段持有的临时资源。
            request->Preparation.reset();
            request->Receipt->Complete(OutcomeKind::kFailed, std::move(report));
            continue;
        }
        std::optional<SceneInstanceId> created;
        if (*change)
        {
            const auto& committed = **change;
            report.Instance = committed.Instance;
            if (const auto* instance = Data->FindInstance(committed.Instance))
            {
                report.Asset = instance->Asset;
                report.Placements = instance->Placements;
            }
            if (committed.Kind == SceneChangeKind::kAdded)
            {
                created = committed.Instance;
            }
        }
        request->Preparation.reset();
        request->Receipt->Complete(OutcomeKind::kSucceeded, std::move(report), created, residency);
        if (*change)
        {
            Dispatch(**change);
        }
    }
    Flushing = false;
}

Result<Subscription> SceneGraph::Subscribe(SceneListener listener) noexcept
{
    if (const auto admission = CheckAdmission(); !admission)
    {
        return std::unexpected(admission.error());
    }
    if (!listener.Callback)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneListener));
    }
    if (!Flushing)
    {
        std::erase_if(Data->Listeners, [](const auto& slot) { return !slot->Listener; });
    }
    const auto slot = std::make_shared<detail::ListenerSlot>();
    slot->Listener = std::make_shared<SceneListener>(std::move(listener));
    Data->Listeners.push_back(slot);
    return Subscription(slot);
}

void SceneGraph::Dispatch(const SceneChange& change) noexcept
{
    const auto listeners = Data->Listeners.size();
    for (std::size_t index = 0; index < listeners && !Data->Stopping; ++index)
    {
        // 本轮中的取消可以移除 slot 里的回调，当前调用仍持有自身代码与捕获值。
        if (const auto listener = Data->Listeners.at(index)->Listener)
        {
            listener->Callback->Notify(change);
        }
    }
    std::erase_if(Data->Listeners, [](const auto& slot) { return !slot->Listener; });
}

void SceneGraph::Retire() noexcept
{
    if (std::exchange(Data->Stopping, true))
    {
        return;
    }
    for (const auto& request : Data->Pending)
    {
        request->Receipt->Cancel();
    }
    Data->Pending.clear();
    Data->Residencies.clear();
    const auto listeners = std::exchange(Data->Listeners, {});
    for (const auto& slot : listeners)
    {
        const auto listener = std::exchange(slot->Listener, {});
    }
}
} // namespace pg::scene
