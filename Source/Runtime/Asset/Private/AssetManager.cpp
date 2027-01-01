#include "AssetSourceAccess.h"
#include "IoDispatcher.h"
#include "LoadGraph.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <ModuleCodePin.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>

namespace pg::asset
{
AssetManager::AssetManager(ManagerDesc desc, std::unique_ptr<IoDispatcher> io)
    : Records(std::make_unique<detail::RecordTable>(std::move(desc)))
    , Requests(std::make_unique<detail::RequestTable>(*Records, std::move(io)))
{
}
AssetManager::~AssetManager()
{
    // 兜底路径也要在两个表仍可拒绝重入时销毁用户对象。
    Requests->Destroy();
}

Result<std::unique_ptr<AssetManager>> AssetManager::Create(ManagerDesc desc)
{
    if (auto status = desc.Scheduler.get().CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    if (!desc.Loaders || desc.Domain == 0 || !detail::AssetSourceAccess::Valid(desc.Source))
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    if (desc.Limits.Resident > desc.Limits.Hard)
    {
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    std::set<std::string> seen;
    for (const auto& entry : desc.Types)
    {
        if (entry.Kind.empty() || !seen.insert(entry.Kind).second)
        {
            return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
        }
    }
    if (auto checked = detail::LoadGraph::Validate(desc.Source); !checked)
    {
        return std::unexpected(checked.error());
    }
    constexpr std::size_t kOperations = 256;
    // 已失效的旧来源可能仍在底层阻塞，允许新的安全点读取独立推进。
    auto io = IoDispatcher::Create(
        desc.Scheduler.get(),
        {.Operations = kOperations, .Waiters = kOperations, .ByteLimit = desc.Limits.Hard, .Readers = desc.Readers});
    if (!io)
    {
        return std::unexpected(io.error());
    }
    return std::unique_ptr<AssetManager>(new AssetManager(std::move(desc), std::move(*io)));
}

Status AssetManager::AddUpdateParticipant(ProductId id, std::shared_ptr<UpdateParticipant> participant)
{
    return AddUpdateParticipant(id, std::move(participant), {});
}
Status AssetManager::AddUpdateParticipant(ProductId id, std::shared_ptr<UpdateParticipant> participant,
                                          module::ModuleCodePin protection)
{
    return Requests->AddParticipant(id, std::move(participant), std::move(protection));
}
Status AssetManager::RemoveUpdateParticipant(ProductId id, const std::shared_ptr<UpdateParticipant>& participant)
{
    return Requests->RemoveParticipant(id, participant);
}
Status AssetManager::SetGroupParticipant(std::weak_ptr<GroupParticipant> participant)
{
    return Requests->SetGroupParticipant(std::move(participant));
}
Result<BlockLease> AssetManager::ReopenBlock(ProductId id) { return Requests->ReopenBlock(id); }
Result<UpdateTicket> AssetManager::PrepareUpdate(AssetSource source, UpdateReason reason)
{
    UpdateReport report;
    return PrepareUpdate(std::move(source), reason, report);
}
Result<UpdateTicket> AssetManager::PrepareUpdate(AssetSource source, UpdateReason reason, UpdateReport& report)
{
    UpdateReport failure;
    auto ticket = Requests->PrepareUpdate(std::move(source), reason, failure);
    report = std::move(failure);
    return ticket;
}
// 按值固定票据，避免在参与方回调期间借用宿主的票据存储。
Status AssetManager::CommitUpdate(UpdateTicket ticket)
{
    UpdateReport report;
    return CommitUpdate(std::move(ticket), report);
}
// NOLINTNEXTLINE(performance-unnecessary-value-param)
Status AssetManager::CommitUpdate(UpdateTicket ticket, UpdateReport& report)
{
    UpdateReport result;
    auto status = Requests->FinishUpdate(ticket, &result);
    report = std::move(result);
    return status;
}
// NOLINTNEXTLINE(performance-unnecessary-value-param)
Status AssetManager::AbortUpdate(UpdateTicket ticket) { return Requests->FinishUpdate(ticket, nullptr); }

Result<ClientId> AssetManager::OpenClient() { return Requests->OpenClient(); }
Status AssetManager::CloseClient(const ClientId& client) { return Requests->CloseClient(client); }
Result<AssetLoadHandle> AssetManager::LoadAsync(LoadSpec spec, LoadOptions options)
{
    return Requests->Submit(std::move(spec), std::move(options));
}
Result<AssetLoadHandle> AssetManager::Retry(const LoadReport& failure, LoadOptions options)
{
    return Requests->Submit(failure.Requested, std::move(options), &failure);
}
bool AssetManager::ShouldRefreshFailure(const LoadReport& failure) const
{
    return Requests->ShouldRefreshFailure(failure);
}
Result<std::size_t> AssetManager::Pump(std::size_t limit) { return Requests->Pump(limit); }

Status AssetManager::TryUnload(ProductId id)
{
    if (auto result = Records->Retire(id); !result)
    {
        return result;
    }
    return Records->Collect();
}
Result<std::uint64_t> AssetManager::TrimIdle(std::uint64_t targetIdleBytes)
{
    return Records->TrimIdle(targetIdleBytes);
}
Result<std::uint64_t> AssetManager::ClearIdle() { return TrimIdle(0); }
AssetStats AssetManager::Inspect() const { return Requests->Inspect(); }

Result<bool> AssetManager::Resolve(ProductId id, std::string_view kind, const std::type_info& type,
                                   detail::RecordKey& cache, detail::External* acquire) const
{
    return Records->Resolve(id, kind, type, cache, acquire);
}
} // namespace pg::asset
