#include "RequestTable.h"
#include "AssetSourceAccess.h"
#include "BudgetLedger.h"
#include "IoDispatcher.h"
#include "LoadGraph.h"
#include "RecordTable.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetUpdate.h>
#include <Check.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace pg::asset
{
namespace detail
{
void LoadRequest::DropLocked() noexcept
{
    for (auto* record : Held)
    {
        --record->Counts.Requests;
    }
    Held.clear();
}

void LoadRequest::FinishLocked(LoadReport result, Record* ready)
{
    DropLocked();
    if (ready != nullptr)
    {
        if (ready->Counts.Requests == std::numeric_limits<std::uint64_t>::max())
        {
            result.Failure = MakeAssetError(AssetError::kCapacityExhausted);
        }
        else
        {
            ++ready->Counts.Requests;
            Held.push_back(ready);
        }
    }
    result.Requested = std::move(Report.Requested);
    Report = std::move(result);
    Complete = true;
    if (Group != nullptr)
    {
        Group->FinishedLocked();
    }
}

RequestTable::RequestTable(RecordTable& records, std::unique_ptr<IoDispatcher> io)
    : Records(records)
    , Graph(records, std::move(io))
{
}
void RequestTable::Destroy()
{
    PG_CHECK(BeginClose(), "AssetManager must drain outside host callbacks");
    if (!Graph.Io)
    {
        return;
    }
    Driving = true;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        for (auto& [_, entry] : Entries)
        {
            entry->ReleaseLocked();
        }
    }
    Graph.DrainSynchronously();
    DrainReport report;
    Records.DrainRecords(nullptr, module::ModuleId(), report);
    PG_CHECK(report.Blockers.empty(), "AssetManager must outlive asset leases");
    ReleaseInputs();
}

void RequestTable::StopUpdates(module::ModuleId provider)
{
    PendingUpdate.reset();
    // 先排空已准备的回调，再释放登记和保护，允许另一个宿主复用参与方。
    for (auto& [_, listeners] : Listeners)
    {
        std::erase_if(listeners,
                      [&](const auto& subscription)
                      {
                          if (provider.IsValid() && subscription.Protection.Owner() != provider)
                          {
                              return false;
                          }
                          if (const auto participant = subscription.Listener.lock())
                          {
                              participant->Registered.clear();
                          }
                          return true;
                      });
    }
    std::erase_if(Listeners, [](const auto& entry) { return entry.second.empty(); });
}

Status RequestTable::RemoveParticipant(ProductId id, const std::shared_ptr<UpdateParticipant>& participant)
{
    if (auto status = CheckUpdate(); !status)
    {
        return status;
    }
    if (PendingUpdate)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    const auto it = Listeners.find(id);
    if (!participant || it == Listeners.end() ||
        std::erase_if(it->second, [&](const auto& entry) { return entry.Listener.lock() == participant; }) == 0)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    participant->Registered.clear();
    return {};
}

Result<ClientId> RequestTable::OpenClient()
{
    if (auto status = Records.CheckHost(); !status)
    {
        return std::unexpected(status.error());
    }
    const std::scoped_lock lock(Records.Gate->Mutex);
    if (Records.Gate->Closing)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (NextClient == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    Clients.insert(++NextClient);
    ClientId client;
    client.Domain = Records.Config.Domain;
    client.Value = NextClient;
    client.Gate = Records.Gate;
    return client;
}

Status RequestTable::CloseClient(const ClientId& client)
{
    if (auto status = CheckUpdate(); !status)
    {
        return status;
    }
    std::vector<std::unique_ptr<Delivery>> revoked;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        if (client.Gate.lock() != Records.Gate || client.Domain != Records.Config.Domain ||
            Clients.erase(client.Value) == 0)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
        for (auto& [_, entry] : Entries)
        {
            if (entry->Client == client)
            {
                entry->ReleaseLocked();
                revoked.push_back(std::move(entry->Notice));
            }
        }
    }
    Driving = true;
    revoked.clear();
    Graph.Prune();
    Driving = false;
    return {};
}

Result<AssetLoadHandle> RequestTable::Submit(LoadSpec spec, LoadOptions options, const LoadReport* retry)
{
    return SubmitBatch({&spec, 1}, BatchPolicy::kAllOrNothing, std::move(options), retry);
}

bool RequestTable::ShouldRefreshFailure(const LoadReport& failure) const
{
    if (!failure.Failure || !Records.CheckHost() || failure.Domain != Records.Config.Domain)
    {
        return false;
    }
    const std::scoped_lock lock(Records.Gate->Mutex);
    if (Records.Gate->Closing || Records.Gate->Table == nullptr)
    {
        return false;
    }
    if (failure.Batch != AssetSourceAccess::Batch(Records.SourceFor(failure.Id)).Value)
    {
        return true;
    }
    const auto* record = Records.Find(failure.Id);
    if (record == nullptr || failure.Attempt == 0)
    {
        return false;
    }
    if (record->Current || (failure.Generation != 0 && record->Key.Generation != failure.Generation))
    {
        return true;
    }
    const auto cold = [&](const auto& member)
    {
        const auto* peer = Records.Find(member.Id);
        return peer == nullptr || (!peer->Current && !peer->InFlight);
    };
    if (*failure.Failure == MakeAssetError(AssetError::kLimitExceeded) && record->Denied)
    {
        // 只扣除重试时仍需重新预留的成员。已驻留和仍在途的占用已经计入账本。
        auto limit = Records.Config.Limits.Resident;
        for (const auto& member : failure.ColdPeers)
        {
            if (cold(member))
            {
                if (member.Bytes > limit)
                {
                    return false;
                }
                limit -= member.Bytes;
            }
        }
        auto plan = *record->Denied;
        const auto& stats = Records.Ledger.State->Stats;
        plan.Used = stats.ResidentBytes;
        plan.Reserved = stats.ReservedBytes;
        plan.Reclaimable = 0;
        return plan.Fits(limit, Records.Config.Limits.Resident);
    }
    if (*failure.Failure == MakeAssetError(AssetError::kBusy))
    {
        return !record->InFlight && record->Counts.State != RecordState::kLoading;
    }
    if (failure.Stage == LoadStage::kRead && *failure.Failure == MakeAssetError(AssetError::kCapacityExhausted))
    {
        std::size_t slots = 1;
        for (const auto& member : failure.ColdPeers)
        {
            if (cold(member))
            {
                ++slots;
            }
        }
        return Graph.Io && Graph.Io->HasReadSlots(slots);
    }
    // 普通请求可能在同轮接纳时先取得旧故障，显式恢复随后才开始。
    return failure.Stage == LoadStage::kRead && record->PendingAttempt != failure.Attempt;
}

Result<std::size_t> RequestTable::Pump(std::size_t limit)
{
    if (auto status = Records.Config.Scheduler.get().CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    if (Driving || Records.Collecting)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kReentrant));
    }
    if (Records.Gate->Closing)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    Driving = true;
    std::vector<std::shared_ptr<LoadGroup>> entries;
    Waiters items;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        for (const auto& [_, entry] : Entries)
        {
            entries.push_back(entry);
            for (auto& item : entry->Items)
            {
                items.emplace_back(entry, &item);
            }
        }
    }
    auto status = Graph.Advance(items);
    std::size_t delivered{};
    for (const auto& entry : entries)
    {
        std::unique_ptr<Delivery> notice;
        bool deliver{};
        {
            const std::scoped_lock lock(Records.Gate->Mutex);
            if (!entry->Active)
            {
                notice = std::move(entry->Notice);
                Entries.erase(entry->Items.front().Serial);
            }
            else if (entry->Remaining == 0 && entry->Notice && delivered < limit)
            {
                notice = std::move(entry->Notice);
                deliver = true;
                ++delivered;
            }
        }
        if (deliver && notice->Options.Completion)
        {
            notice->Options.Completion();
        }
    }
    Driving = false;
    if (!status)
    {
        return std::unexpected(status.error());
    }
    return delivered;
}
} // namespace detail

AssetLoadHandle::AssetLoadHandle(std::shared_ptr<detail::LoadGroup> state) noexcept
    : State(std::move(state))
{
}
AssetLoadHandle::~AssetLoadHandle() { Release(); }
AssetLoadHandle::AssetLoadHandle(AssetLoadHandle&&) noexcept = default;
AssetLoadHandle& AssetLoadHandle::operator=(AssetLoadHandle&& other) noexcept
{
    if (this != &other)
    {
        Release();
        State = std::move(other.State);
    }
    return *this;
}

bool AssetLoadHandle::IsActive() const
{
    if (!State)
    {
        return false;
    }
    const std::scoped_lock lock(State->Gate->Mutex);
    return State->Active;
}
bool AssetLoadHandle::IsComplete() const
{
    if (!State)
    {
        return false;
    }
    const std::scoped_lock lock(State->Gate->Mutex);
    return State->Remaining == 0;
}

Status AssetLoadHandle::Cancel()
{
    if (State)
    {
        const std::scoped_lock lock(State->Gate->Mutex);
        if (State->Active && State->Remaining != 0)
        {
            State->Failure = MakeAssetError(AssetError::kCancelled);
            for (auto& item : State->Items)
            {
                if (item.Waiting())
                {
                    item.LastSubmission = State->Gate->Submitted;
                    item.Cancelling = true;
                }
            }
            return {};
        }
    }
    return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
}

void AssetLoadHandle::Release() noexcept
{
    if (const auto held = std::move(State))
    {
        const std::scoped_lock lock(held->Gate->Mutex);
        held->ReleaseLocked();
    }
}

Result<LoadReport> AssetLoadHandle::InspectItem(std::size_t index) const
{
    if (State && index < State->Items.size())
    {
        const std::scoped_lock lock(State->Gate->Mutex);
        if (State->Active)
        {
            return State->Items.at(index).Report;
        }
    }
    return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
}

Result<detail::External> AssetLoadHandle::AcquireResult(std::size_t index, std::string_view kind,
                                                        const std::type_info& type) const
{
    if (State && index < State->Items.size())
    {
        const std::scoped_lock lock(State->Gate->Mutex);
        if (State->Active)
        {
            if (State->Remaining != 0)
            {
                return std::unexpected(MakeAssetError(AssetError::kBusy));
            }
            const auto& item = State->Items.at(index);
            if (item.Report.Failure)
            {
                return std::unexpected(*item.Report.Failure);
            }
            if (State->Failure)
            {
                return std::unexpected(*State->Failure);
            }
            // 与 CloseClient 互斥，在同一临界区把请求持有转换成独立外部持有。
            detail::External held;
            auto& record = *item.Held.front();
            if (auto result = record.Table->Acquire(record, kind, type, &held); !result)
            {
                return std::unexpected(result.error());
            }
            return held;
        }
    }
    return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
}
} // namespace pg::asset
