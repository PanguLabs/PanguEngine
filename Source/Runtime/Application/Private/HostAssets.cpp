#include "AssetLoaderBridge.h"
#include "HostAssetAccess.h"
#include "RenderAssetBinding.h"
#include "RenderAssetUpdates.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetModule.h>
#include <AssetSource.h>
#include <AssetSourceAccess.h>
#include <Check.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostServiceAccess.h>
#include <InputAssets.h>
#include <IoDispatcher.h>
#include <LoaderRegistry.h>
#include <MappingAsset.h>
#include <ModuleDeclaration.h>
#include <ModuleError.h>
#include <ModuleUse.h>
#include <RegistrationContext.h>
#include <RenderAssets.h>
#include <Result.h>
#include <SceneAsset.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <TaskModule.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <initializer_list>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace pg::app
{
namespace
{
constexpr module::DeclarationId kAssetSlot{.Bytes = {std::byte{0xdb}, std::byte{0x44}, std::byte{0x04}}};
constexpr module::DeclarationId kObserver{.Bytes = {std::byte{0xdb}, std::byte{0x44}, std::byte{0x05}}};
struct Observer
{
    HostAssetObserver Report;
    HostAssetObservation Stats;
};
struct AssetSlot
{
    bool Active{};
    std::uint64_t LastInstance{};
    std::shared_ptr<detail::HostAssetAccess> Access;
};

[[nodiscard]] Result<input::CookedMappingIndex> ReadMappingIndex(const asset::AssetSource& source,
                                                                 task::TaskScheduler& scheduler, std::uint64_t limit,
                                                                 std::string& diagnostic)
{
    constexpr asset::ChunkId kIndex{.Owner = asset::Package{}, .Kind = asset::ChunkKind::kInputIndex};
    if (source.FindChunk(kIndex) == nullptr)
    {
        return input::CookedMappingIndex{};
    }
    constexpr std::uint64_t kMaxIndexBytes = 64ULL * 1024U * 1024U;
    auto io = asset::IoDispatcher::Create(
        scheduler, {.Operations = 1, .Waiters = 1, .ByteLimit = std::min(limit, kMaxIndexBytes)});
    if (!io)
    {
        return std::unexpected(io.error());
    }
    auto ticket = (*io)->Request(source, kIndex, task::Priority::kHigh, [](Result<asset::BlockLease>) noexcept {});
    if (!ticket)
    {
        return std::unexpected(ticket.error());
    }
    auto block = (*io)->Wait(*ticket, std::chrono::steady_clock::time_point::max());
    if (!block)
    {
        return std::unexpected(block.error());
    }
    return input::ParseCookedIndex(block->View(), diagnostic);
}
} // namespace

std::weak_ptr<detail::HostAssetAccess> detail::FindHostAssets(const engine::EngineHost& host)
{
    auto access = engine::detail::HostResourceAccess::Acquire<AssetSlot>(
        host, {.Scope = host.HostScope(), .Owner = kApplicationModuleId, .Declaration = kAssetSlot});
    if (access)
    {
        if (const auto slot = access->TryBorrow())
        {
            return (*slot)->Access;
        }
    }
    return {};
}

Status DeclareHostAssetObserver(module::RegistrationContext& registration, HostAssetObserver observer)
{
    if (observer == nullptr)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidDeclaration));
    }
    return registration.DeclareFactory(kObserver, service::Scope::kHost,
                                       module::ScopeFactory(
                                           [observer](module::ScopeBuildContext& build) noexcept -> Status
                                           {
                                               const auto owned = build.Own(std::make_unique<Observer>(observer));
                                               return owned ? Status{} : std::unexpected(owned.error());
                                           }),
                                       {}, "Host Asset Observer");
}

Status RegisterHostAssets(module::RegistrationContext& context) noexcept
{
    return context.DeclareFactory(kAssetSlot, service::Scope::kHost,
                                  module::ScopeFactory(
                                      [](module::ScopeBuildContext& build) noexcept -> Status
                                      {
                                          const auto owned = build.Own(std::make_unique<AssetSlot>());
                                          return owned ? Status{} : std::unexpected(owned.error());
                                      }),
                                  {}, "Host Assets");
}

struct HostAssets::State
{
    explicit State(module::ScopeBorrow<AssetSlot> slot, asset::AssetSource source)
        : Slot(std::move(slot))
        , Source(std::move(source))
    {
        Slot->Active = true;
    }
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;
    ~State()
    {
        // 失败回滚与正常退出都先归还管理器和任务，禁止清理回调重入装配。
        if (Slot->Access)
        {
            Slot->Access->Revoke();
            Slot->Access.reset();
        }
        if (Manager)
        {
            if (Watch)
            {
                Watch->Stats.Draining = Manager->Inspect();
            }
            asset::DrainReport report;
            for (auto status = Manager->TryClose(report); !status; status = Manager->TryClose(report))
            {
                PG_CHECK(status.error() == asset::MakeAssetError(asset::AssetError::kBusy),
                         "Host assets must drain on host thread");
                std::this_thread::yield();
            }
            if (Watch)
            {
                Watch->Stats.Closed = Manager->Inspect();
                Watch->Report(Watch->Stats);
                Watch.Release();
            }
            Manager.reset();
        }
        asset::detail::AssetSourceAccess::Release(Source);
        Scheduler.reset();
        Slot->Active = false;
    }
    module::ScopeBorrow<AssetSlot> Slot;
    module::ScopeBorrow<Observer> Watch;
    module::ModuleUse TaskUse;
    module::ModuleUse AssetUse;
    asset::AssetSource Source;
    input::CookedMappingIndex Index;
    std::unique_ptr<task::TaskScheduler> Scheduler;
    std::unique_ptr<asset::AssetManager> Manager;
};

HostAssets::HostAssets(std::unique_ptr<State> state)
    : Data(std::move(state))
{
}
HostAssets::~HostAssets() = default;
asset::AssetManager& HostAssets::Manager() noexcept { return *Data->Manager; }
void HostAssets::UseConservativeRenderUpdates() noexcept { Data->Slot->Access->Updates->UseConservativeUpdates(); }
Result<std::shared_ptr<const ShaderPipelineBinding>>
HostAssets::BindShaderPipeline(std::span<const asset::ProductId> stages, std::uint64_t availableBindings)
{
    return Data->Slot->Access->Updates->BindPipeline(Manager(), stages, availableBindings);
}
Status HostAssets::AcquireRenderDefaults(const detail::DefaultSelection& selection, std::string& diagnostic)
{
    if (!Data->Slot->Access->Bindings.empty())
    {
        return std::unexpected(asset::MakeAssetError(asset::AssetError::kBusy));
    }
    auto& defaults = Data->Slot->Access->Defaults;
    const auto status = defaults.Acquire(Manager(), selection);
    if (!status)
    {
        diagnostic = std::format("Stage 默认资产 {} 加载失败 (code={})", defaults.FailedRole(), status.error().Code());
    }
    return status;
}

Status HostAssets::RetryVisibleAsset(const asset::LoadReport& failure)
{
    return detail::RenderAssetBinding::RetryVisible(*Data->Slot->Access, failure);
}

Status detail::RenderAssetBinding::RetryVisible(HostAssetAccess& access, const asset::LoadReport& failure,
                                                const RenderAssetBinding* required)
{
    const auto stale = std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidHandle));
    if (failure.Stage != asset::LoadStage::kRead || !failure.Failure || failure.Attempt == 0)
    {
        return stale;
    }
    // 各 Client 可独立退出。同一 Client、同一入口只申请一次，管理器在下一次 Pump 合并物理读取。
    struct Group
    {
        asset::ClientId Client;
        asset::LoadReport Original;
        std::vector<RequestState*> Waiters;
        std::shared_ptr<asset::AssetLoadHandle> Request;
    };
    std::map<std::pair<std::uint64_t, asset::ProductId>, Group> groups;
    std::vector<RequestState*> queued;
    bool matched = required == nullptr;
    for (auto* binding : access.Bindings)
    {
        if (!binding->Client)
        {
            continue;
        }
        const auto& client = *binding->Client;
        for (auto& [entity, pending] : binding->Pending)
        {
            for (auto* state : {&pending.Resources, &pending.Geometry})
            {
                auto& candidate = *state;
                // 另一场景可能已推进整组完成。本次只查看失败项，不领取无关的成功结果。
                auto cached = candidate.Failure;
                if (candidate.Request && !candidate.Request->IsComplete())
                {
                    if (binding->StillVisible(entity, pending.Held))
                    {
                        queued.push_back(&candidate);
                    }
                    continue;
                }
                if (candidate.Request)
                {
                    for (std::size_t i = 0; i < candidate.Count; ++i)
                    {
                        auto item = candidate.Request->InspectItem(i);
                        if (item && item->Failure)
                        {
                            cached = std::move(*item);
                            break;
                        }
                    }
                }
                if (!cached || cached->Id != failure.Id || cached->Attempt != failure.Attempt ||
                    cached->Generation != failure.Generation || cached->Batch != failure.Batch ||
                    cached->Domain != failure.Domain || !binding->StillVisible(entity, pending.Held))
                {
                    continue;
                }
                matched = matched || required == binding;
                auto& group = groups[{client.Value, cached->Requested.Id}];
                group.Client = client;
                group.Original = std::move(*cached);
                group.Waiters.push_back(&candidate);
            }
        }
    }
    if (!matched || groups.empty())
    {
        return stale;
    }
    for (auto& [_, group] : groups)
    {
        // 保留调用者报告中的私有管理器凭证。相同失败成员可能由不同材质入口请求。
        auto report = failure;
        if (group.Original.Requested.Id != failure.Requested.Id)
        {
            report.Requested = group.Original.Requested;
            report.Chain = group.Original.Chain;
        }
        auto request = access.Manager()->Retry(report, {.Client = group.Client});
        if (!request)
        {
            return std::unexpected(request.error());
        }
        group.Request = std::make_shared<asset::AssetLoadHandle>(std::move(*request));
    }
    // 未完成的批次可能尚未解析到失败的 Hard 子项。等实际报告到达后再按本次尝试匹配。
    for (auto* candidate : queued)
    {
        candidate->ApprovedRetries.insert(failure.Attempt);
    }
    for (const auto& [_, group] : groups)
    {
        for (auto* candidate : group.Waiters)
        {
            candidate->Failure.reset();
            candidate->ApprovedRetries.clear();
            candidate->Request = group.Request;
            candidate->Count = 1;
        }
    }
    return {};
}

void HostAssets::RecordStartup()
{
    if (Data->Watch)
    {
        Data->Watch->Stats.Loaded = Data->Manager->Inspect();
    }
}
const asset::AssetSource& HostAssets::Source() const noexcept { return Data->Source; }
bool HostAssets::UsesCatalog(const asset::AssetSource& source) const noexcept
{
    return asset::detail::AssetSourceAccess::Valid(source) &&
           asset::detail::AssetSourceAccess::Batch(Data->Source) == asset::detail::AssetSourceAccess::Batch(source);
}
const input::CookedMappingIndex& HostAssets::MappingIndex() const noexcept { return Data->Index; }

// 显式宿主装配会占用此 Host 的唯一槽位，并在销毁后交还。
// NOLINTNEXTLINE(misc-const-correctness)
Result<std::unique_ptr<HostAssets>> OpenHostAssets(engine::EngineHost& host, asset::AssetSource source,
                                                   asset::BudgetLimits limits, std::string* diagnostic)
{
    if (diagnostic != nullptr)
    {
        diagnostic->clear();
    }
    auto access = engine::detail::HostResourceAccess::Acquire<AssetSlot>(
        host, {.Scope = host.HostScope(), .Owner = kApplicationModuleId, .Declaration = kAssetSlot});
    if (!access)
    {
        return std::unexpected(access.error());
    }
    auto slot = access->TryBorrow();
    if (!slot)
    {
        return std::unexpected(slot.error());
    }
    if ((*slot)->Active)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kDeclarationConflict));
    }
    if (!asset::detail::AssetSourceAccess::Valid(source))
    {
        return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidSource));
    }
    auto state = std::make_unique<HostAssets::State>(std::move(*slot), std::move(source));
    auto taskUse = host.AcquireModuleUse(task::kTaskModuleId);
    if (!taskUse)
    {
        return std::unexpected(taskUse.error());
    }
    state->TaskUse = std::move(*taskUse);
    auto assetUse = host.AcquireModuleUse(asset::kAssetModuleId);
    if (!assetUse)
    {
        return std::unexpected(assetUse.error());
    }
    state->AssetUse = std::move(*assetUse);
    auto registry = BuildLoaderRegistry(host);
    if (!registry)
    {
        return std::unexpected(registry.error());
    }
    auto scheduler = task::TaskScheduler::Create({.Workers = 2, .Capacity = 256});
    if (!scheduler)
    {
        return std::unexpected(scheduler.error());
    }
    state->Scheduler = std::move(*scheduler);
    std::string discarded;
    auto index = ReadMappingIndex(state->Source, *state->Scheduler, limits.Hard,
                                  diagnostic != nullptr ? *diagnostic : discarded);
    if (!index)
    {
        return std::unexpected(index.error());
    }
    state->Index = std::move(*index);
    auto bound = input::BindMappingIndex(state->Source, state->Index.Members);
    if (!bound)
    {
        return std::unexpected(bound.error());
    }
    state->Source = std::move(*bound);
    using asset::AssetTypeRegistration;
    auto manager = asset::AssetManager::Create({
        .Source = state->Source,
        .Domain = host.HostScope().Domain,
        .Limits = std::move(limits),
        .Loaders = std::make_shared<asset::LoaderRegistry>(std::move(*registry)),
        .Scheduler = *state->Scheduler,
        .Types =
            {
                AssetTypeRegistration::For<ecs::SceneAsset>(),
                AssetTypeRegistration::For<MeshAsset>(),
                AssetTypeRegistration::For<MaterialAsset>(),
                AssetTypeRegistration::For<TextureAsset>(),
                AssetTypeRegistration::For<ShaderInterface>(),
                AssetTypeRegistration::For<input::MappingProduct>(),
            },
    });
    if (!manager)
    {
        return std::unexpected(manager.error());
    }
    state->Manager = std::move(*manager);
    const auto declarations = host.InspectDeclarations();
    if (!declarations)
    {
        return std::unexpected(declarations.error());
    }
    for (const auto& entry : *declarations)
    {
        if (entry.Id != kObserver)
        {
            continue;
        }
        auto observer = engine::detail::HostResourceAccess::Acquire<Observer>(
            host, {.Scope = host.HostScope(), .Owner = entry.Owner, .Declaration = kObserver});
        if (!observer)
        {
            return std::unexpected(observer.error());
        }
        auto watch = observer->TryBorrow();
        if (!watch)
        {
            return std::unexpected(watch.error());
        }
        state->Watch = std::move(*watch);
        state->Watch->Stats = {};
        state->Watch->Stats.Opened = state->Manager->Inspect();
        break;
    }
    auto updates = std::make_shared<detail::RenderAssetUpdates>(state->Source);
    if (const auto registered = state->Manager->SetGroupParticipant(updates); !registered)
    {
        return std::unexpected(registered.error());
    }
    state->Slot->Access =
        std::make_shared<detail::HostAssetAccess>(*state->Manager, ++state->Slot->LastInstance, std::move(updates));
    return std::unique_ptr<HostAssets>(new HostAssets(std::move(state)));
}
} // namespace pg::app
