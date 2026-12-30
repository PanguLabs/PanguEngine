#include "UpdateGroup.h"
#include "AssetSourceAccess.h"
#include "BudgetLedger.h"
#include "IoDispatcher.h"
#include "LoadGraph.h"
#include "LoaderRegistry.h"
#include "Payload.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <Check.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <stop_token>
#include <utility>
#include <vector>

namespace pg::asset::detail
{
namespace
{
constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
constexpr auto kDeadline = std::chrono::steady_clock::time_point::max();

[[nodiscard]] Result<BlockLease> ReadMain(IoDispatcher& io, const AssetSource& source, ProductId id, Charge& held)
{
    auto read = io.Request(source, {.Owner = id}, task::Priority::kCritical, [](Result<BlockLease>) noexcept {}, &held);
    if (!read)
    {
        return std::unexpected(read.error());
    }
    auto block = io.Wait(*read, kDeadline);
    if (!block && io.EffectivePriority(*read))
    {
        PG_CHECK(io.Cancel(*read), "Missing asset read");
    }
    return block;
}

bool Equivalent(const AssetSource& old, const AssetSource& next, ProductId id)
{
    const auto* before = old.FindProduct(id);
    const auto* after = next.FindProduct(id);
    if (before == nullptr || after == nullptr)
    {
        return false;
    }
    const ChunkId chunk{.Owner = id};
    return before->Kind == after->Kind && before->Encoding == after->Encoding &&
           before->EncodingVersion == after->EncodingVersion && before->Dependencies == after->Dependencies &&
           before->RecipeDigest == after->RecipeDigest && before->BlockSize == after->BlockSize &&
           old.FindChunk(chunk)->Sha256 == next.FindChunk(chunk)->Sha256;
}
} // namespace

UpdateTransaction::~UpdateTransaction()
{
    // 按准备的逆序撤销尚未提交的组，全部结束后才释放宿主与提案。
    while (!Groups.empty())
    {
        Groups.pop_back();
    }
}

UpdateGroup::~UpdateGroup()
{
    if (!Committed)
    {
        if (Change)
        {
            Change->Abort();
            Change.reset();
        }
        for (const auto& participant : Ready | std::views::reverse)
        {
            participant->Abort();
        }
    }
    // 候选不进入 Retired。按父先子后的次序销毁，确保父析构期间具体子版本仍可用。
    for (const auto id : Order | std::views::reverse)
    {
        Items.at(id).Version.reset();
    }
}

std::vector<std::unique_ptr<UpdateGroup>> UpdateGroup::Partition(const RecordTable& records, const AssetSource& source,
                                                                 const GroupParticipant* host)
{
    // 新旧两侧的 Hard 边都参加分组，切断旧边也不能暴露半组状态。
    std::map<ProductId, std::set<ProductId>> links;
    const auto connect = [&](const ProductInfo& product)
    {
        auto& children = links[product.Id];
        for (const auto& edge : product.Dependencies)
        {
            if (edge.Load == LoadPolicy::kHard)
            {
                children.insert(edge.Id);
                links[edge.Id].insert(product.Id);
            }
        }
    };
    for (const auto& [id, old] : records.Sources)
    {
        connect(*old.FindProduct(id));
    }
    std::set<ProductId> requested;
    for (const auto& [id, _] : AssetSourceAccess::Products(source))
    {
        const auto& product = *source.FindProduct(id);
        connect(product);
        if (host == nullptr || !records.Sources.contains(id) || Equivalent(records.Sources.at(id), source, id))
        {
            continue;
        }
        for (const auto& edge : product.Dependencies)
        {
            if (edge.Load != LoadPolicy::kSoft || source.FindProduct(edge.Id) == nullptr ||
                !host->NeedsSoftTarget(product, edge))
            {
                continue;
            }
            // 已就绪且版本相同的目标仍独立迁移，消费者在提交前复核持有。
            const auto* record = records.Find(edge.Id);
            if (record != nullptr && record->Current && Equivalent(records.Sources.at(edge.Id), source, edge.Id))
            {
                continue;
            }
            links[id].insert(edge.Id);
            links[edge.Id].insert(id);
            requested.insert(edge.Id);
        }
    }
    std::vector<std::unique_ptr<UpdateGroup>> groups;
    while (!links.empty())
    {
        auto group = std::make_unique<UpdateGroup>();
        std::vector<ProductId> pending{links.begin()->first};
        bool migrated = false;
        while (!pending.empty())
        {
            const auto id = pending.back();
            pending.pop_back();
            const auto entry = links.extract(id);
            if (!entry)
            {
                continue;
            }
            group->Members.insert(id);
            if (requested.contains(id))
            {
                group->Requested.insert(id);
            }
            pending.insert(pending.end(), entry.mapped().begin(), entry.mapped().end());
            const auto it = records.Sources.find(id);
            if (it == records.Sources.end() || !Equivalent(it->second, source, id))
            {
                group->Changed.insert(id);
            }
            else if (AssetSourceAccess::Batch(it->second) != AssetSourceAccess::Batch(source))
            {
                migrated = true;
            }
        }
        if (migrated || group->HasChanges())
        {
            groups.push_back(std::move(group));
        }
    }
    return groups;
}

Status UpdateGroup::Prepare(LoadGraph& graph, const AssetSource& source, UpdateReason reason,
                            const Participants& participants, GroupParticipant* host)
{
    const auto& records = graph.Records;
    std::map<ProductId, std::set<ProductId>> parents;
    std::map<ProductId, std::size_t> remaining;
    std::vector<ProductId> sorted;
    auto required = std::move(Requested);
    for (const auto id : Members)
    {
        if (records.Blocked.contains(id))
        {
            return std::unexpected(MakeAssetError(AssetError::kClosed));
        }
        auto& item = Items[id];
        const auto* record = records.Find(id);
        if (record != nullptr)
        {
            item.Expected = record->Key;
            item.Revision = record->Counts.Revision;
        }
        const auto* product = source.FindProduct(id);
        if (product == nullptr)
        {
            if (record != nullptr && (record->Current || record->InFlight))
            {
                return std::unexpected(MakeAssetError(AssetError::kBusy));
            }
            continue;
        }
        if (const auto* before = records.FindProduct(id); before != nullptr && before->Kind != product->Kind)
        {
            return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
        }
        if (Changed.contains(id))
        {
            if (auto lease = records.Config.Loaders->Resolve(*product); !lease)
            {
                return std::unexpected(lease.error());
            }
        }
        auto& count = remaining[id];
        for (const auto& edge : product->Dependencies)
        {
            if (edge.Load == LoadPolicy::kHard && parents[edge.Id].insert(id).second)
            {
                ++count;
            }
        }
        if (count == 0)
        {
            sorted.push_back(id);
        }
    }
    // 按子先父后传播具体绑定变化。只使用逻辑身份的父项沿用原载荷。
    for (std::size_t i = 0; i < sorted.size(); ++i)
    {
        const auto id = sorted.at(i);
        for (const auto parent : parents[id])
        {
            if (--remaining.at(parent) == 0)
            {
                sorted.push_back(parent);
            }
            const auto* record = records.Find(parent);
            if (Changed.contains(id) && record != nullptr && record->Current &&
                std::ranges::any_of(record->Current->Children.Pins,
                                    [&](const auto& pin) { return pin->Owner->Key.Id == id; }))
            {
                Changed.insert(parent);
            }
        }
        // 首次出现的产品只接纳映射，除非在用父项需要它，否则保持按需读取。
        if (Changed.contains(id) && Items.at(id).Revision != 0)
        {
            required.insert(id);
        }
    }
    if (sorted.size() != remaining.size())
    {
        return std::unexpected(MakeAssetError(AssetError::kDependencyCycle));
    }
    for (const auto id : sorted | std::views::reverse)
    {
        if (!required.contains(id))
        {
            continue;
        }
        const auto& item = Items.at(id);
        if (item.Revision != 0)
        {
            Budget->Replacing.push_back(item.Expected);
        }
        for (const auto& edge : source.FindProduct(id)->Dependencies)
        {
            if (edge.Load == LoadPolicy::kHard && (Changed.contains(edge.Id) || Items.at(edge.Id).Revision == 0))
            {
                required.insert(edge.Id);
            }
        }
    }
    for (const auto id : sorted)
    {
        if (!required.contains(id))
        {
            continue;
        }
        if (auto status = Assemble(graph, source, id); !status)
        {
            return status;
        }
        Order.push_back(id);
    }
    for (const auto id : Order)
    {
        const auto it = participants.find(id);
        if (it == participants.end())
        {
            continue;
        }
        for (const auto& listener : it->second)
        {
            if (auto held = listener.lock())
            {
                if (auto result = held->Prepare(reason, Items.at(id).Version->Value); !result)
                {
                    return result;
                }
                Ready.push_back(std::move(held));
            }
        }
    }
    if (host != nullptr)
    {
        // Order 只包含重装项，来源迁移、删除和未驻留成员也必须参与整组决策。
        std::vector<GroupItem> view;
        view.reserve(Items.size());
        for (auto& [id, item] : Items)
        {
            const auto* candidate = item.Version ? &item.Version->Value : nullptr;
            view.push_back({
                .Id = id,
                .Candidate = candidate,
                .ContentChanged = Changed.contains(id),
                .Reservations = GroupReservations(candidate, item.Holds),
            });
        }
        auto change = host->PrepareGroup(reason, source, view);
        if (!change)
        {
            return std::unexpected(change.error());
        }
        if (!*change)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
        Change = std::move(*change);
    }
    return {};
}

Status UpdateGroup::Validate() const { return Change ? Change->Validate() : Status{}; }

Status UpdateGroup::Assemble(LoadGraph& graph, const AssetSource& source, ProductId id)
{
    auto& records = graph.Records;
    auto& item = Items.at(id);
    auto* record = records.Find(id);
    const auto& product = *source.FindProduct(id);
    if (record == nullptr)
    {
        item.NewRecord = std::make_unique<Record>();
        record = item.NewRecord.get();
        record->Table = &records;
        record->Kind = product.Kind;
        record->Key = {.Gate = records.Gate, .Id = id, .Domain = records.Config.Domain, .Generation = 1};
    }
    else if (record->InFlight)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    auto lease = records.Config.Loaders->Resolve(product);
    if (!lease)
    {
        return std::unexpected(lease.error());
    }
    auto estimate = lease->Estimate(product);
    if (!estimate)
    {
        return std::unexpected(estimate.error());
    }
    auto reserved = records.Ledger.ReserveUpdate(Budget, id, lease->Owner(), *estimate, product.BlockSize);
    if (!reserved)
    {
        return std::unexpected(reserved.error());
    }
    item.Held = std::move(*reserved);
    auto block = ReadMain(*graph.Io, source, id, *item.Held);
    if (!block)
    {
        return std::unexpected(block.error());
    }
    auto& scheduler = records.Config.Scheduler.get();
    std::optional<Result<DecodedPayload>> decoded;
    auto task = scheduler.Submit({
        .Work = [&](std::stop_token stop) noexcept -> Status
        {
            decoded.emplace(lease->Decode(product, std::move(*block), std::move(stop), item.Held.get()));
            return {};
        },
        .Priority = task::Priority::kCritical,
    });
    if (!task)
    {
        return std::unexpected(task.error());
    }
    PG_CHECK(scheduler.Wait(task->Ticket(), kDeadline), "Update decode must drain before releasing inputs");
    PG_CHECK(scheduler.ReleaseCompletion(task->Ticket()), "Missing update completion");
    if (!decoded)
    {
        return std::unexpected(MakeAssetError(AssetError::kCancelled));
    }
    if (!*decoded)
    {
        return std::unexpected(decoded->error());
    }
    HardDependencies children;
    {
        const std::scoped_lock lock(records.Gate->Mutex);
        std::set<ProductId> seen;
        for (const auto& edge : product.Dependencies)
        {
            if (edge.Load != LoadPolicy::kHard || !seen.insert(edge.Id).second)
            {
                continue;
            }
            auto* child = Items.at(edge.Id).Version.get();
            if (child == nullptr)
            {
                const auto* owner = records.Find(Items.at(edge.Id).Expected);
                if (owner == nullptr || !owner->Current)
                {
                    return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
                }
                child = owner->Current.get();
            }
            if (auto result = children.BindLocked(*child); !result)
            {
                return result;
            }
        }
    }
    auto value = lease->Finalize(std::move(**decoded), children.View(), item.Held.get());
    if (!value)
    {
        return std::unexpected(value.error());
    }
    if (value->Type() == nullptr || !records.Matches(product.Kind, *value->Type()))
    {
        return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
    }
    if (!lease->Instance()->BindsPayloads())
    {
        children.KeepIdentities();
    }
    if (auto status = records.Ledger.SealUpdate(item.Held, value->Size()); !status)
    {
        return status;
    }
    item.Version = std::make_unique<PayloadVersion>(*record, std::move(children), std::move(*value));
    return {};
}

void UpdateGroup::RejectLocked(RecordTable& records) const
{
    for (const auto id : Members)
    {
        if (!records.Sources.contains(id))
        {
            records.Rejected.insert(id);
        }
    }
}

Status UpdateGroup::PublishLocked(LoadGraph& graph, const AssetSource& source)
{
    auto& records = graph.Records;
    std::size_t available = records.Slots.max_size() - records.Slots.size();
    for (const auto& [id, item] : Items)
    {
        const auto* record = records.Find(id);
        if ((record != nullptr &&
             (record != records.Find(item.Expected) || record->Counts.Revision != item.Revision)) ||
            (record == nullptr && item.Expected.Generation != 0))
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
        // 空记录在 Prepare 后可能重新发起读取，代次与修订均不变。须在解绑预算前保留槽位。
        if (record != nullptr && source.FindProduct(id) == nullptr &&
            (record->Current || record->InFlight || record->Counts.State == RecordState::kLoading))
        {
            return std::unexpected(MakeAssetError(AssetError::kBusy));
        }
        if (item.Version && (item.Revision == kMax || graph.Sequence == kMax ||
                             item.Holds.size() > kMax - item.Version->Owner->Counts.External))
        {
            return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
        }
        if (item.NewRecord)
        {
            if (available == 0)
            {
                return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
            }
            --available;
        }
    }
    if (Order.size() > kMax - graph.Sequence)
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    // 与借用、弱提升和预算增长共用同一门锁，复核和切换间不可插入新借用。
    const ReservationPlan finalCheck;
    if (auto result = records.Ledger.CheckUpdateLocked(*Budget, finalCheck, 0); !result)
    {
        return result;
    }
    records.Gate->Publishing = true;
    graph.InvalidateLocked(Members);
    for (const auto id : Members)
    {
        records.Rejected.erase(id);
        if (source.FindProduct(id) == nullptr)
        {
            if (auto* record = records.Find(id))
            {
                records.RetireLocked(*record);
            }
            records.Sources.erase(id);
        }
        else
        {
            records.Sources.insert_or_assign(id, source);
        }
    }
    for (const auto id : Order)
    {
        auto& item = Items.at(id);
        auto& record = *item.Version->Owner;
        if (item.NewRecord)
        {
            record.Key.Slot = records.Slots.size();
            record.Counts.Slot = record.Key.Slot;
            record.Counts.Generation = record.Key.Generation;
            records.Index.emplace(id, record.Key.Slot);
            records.Slots.push_back(std::move(item.NewRecord));
        }
        if (record.Current)
        {
            records.Retired.push_back(std::move(record.Current));
        }
        records.Ledger.TransferLocked(item.Held);
        item.Version->Value.Object.get_deleter().Budget.reset();
        record.Current = std::move(item.Version);
        for (const auto& hold : item.Holds)
        {
            ++record.Counts.External;
            hold->reset(&record);
        }
        ++record.Counts.Revision;
        record.Attempt = ++graph.Sequence;
        record.PendingAttempt = record.Attempt;
        record.Counts.State = RecordState::kReady;
        record.Denied.reset();
        records.Touch(record);
    }
    return {};
}

void UpdateGroup::Commit()
{
    for (const auto& participant : Ready)
    {
        participant->Commit();
    }
    if (Change)
    {
        Change->Commit();
    }
    Committed = true;
}

void UpdateGroup::Notify()
{
    Change.reset();
    for (const auto& participant : Ready)
    {
        if (auto result = participant->Notify(); !result)
        {
            participant->OnNotifyFailure(result.error());
        }
    }
    Ready.clear();
}

Status RequestTable::CheckUpdate() const
{
    if (auto status = Records.Config.Scheduler.get().CheckHostProgress(); !status)
    {
        return status;
    }
    if (Driving || Records.Collecting)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kReentrant));
    }
    if (Records.Gate->Closing)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    return {};
}

Status RequestTable::AddParticipant(ProductId id, std::shared_ptr<UpdateParticipant> participant)
{
    if (auto status = CheckUpdate(); !status)
    {
        return status;
    }
    if (PendingUpdate)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (!participant || id == ProductId{})
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    auto& listeners = Listeners[id];
    std::erase_if(listeners, [](const auto& weak) { return weak.expired(); });
    if (std::ranges::any_of(listeners, [&](const auto& weak) { return weak.lock() == participant; }))
    {
        return {};
    }
    if (participant->Registered.test_and_set())
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    listeners.push_back(participant);
    return {};
}

Status RequestTable::SetGroupParticipant(std::weak_ptr<GroupParticipant> participant)
{
    if (auto status = CheckUpdate(); !status)
    {
        return status;
    }
    if (PendingUpdate)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    GroupListener = std::move(participant);
    return {};
}

Result<BlockLease> RequestTable::ReopenBlock(ProductId id)
{
    if (auto status = CheckUpdate(); !status)
    {
        return std::unexpected(status.error());
    }
    std::unique_lock lock(Records.Gate->Mutex);
    if (Records.Blocked.contains(id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (Records.Gate->Publishing)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (!Records.Sources.contains(id))
    {
        return std::unexpected(
            MakeAssetError(Records.Rejected.contains(id) ? AssetError::kNotAdmitted : AssetError::kUnknownProduct));
    }
    const auto* record = Records.Find(id);
    if (record == nullptr || !record->Current)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    // 不同组可能停在不同批次。只固定本产品已提交的来源，不触碰 CPU 缓存和 LRU。
    const auto source = Records.Sources.at(id);
    const auto provider = record->Current->Provider;
    lock.unlock();

    // 只预留块，不为 CPU 记录设置 InFlight 或写入加载失败缓存。
    const auto size = source.FindProduct(id)->BlockSize;
    auto held = Records.Ledger.ReserveUpdate(std::make_shared<UpdateBudget>(), id, provider, Footprint(), size);
    if (!held)
    {
        return std::unexpected(held.error());
    }
    Driving = true;
    auto block = ReadMain(*Graph.Io, source, id, **held);
    Driving = false;
    return block;
}

Result<UpdateTicket> RequestTable::PrepareUpdate(AssetSource source, UpdateReason reason)
{
    if (auto status = CheckUpdate(); !status)
    {
        return std::unexpected(status.error());
    }
    if (!AssetSourceAccess::Valid(source) || reason > UpdateReason::kRollback)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    if (UpdateSequence == kMax)
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    if (auto status = LoadGraph::Validate(source); !status)
    {
        return std::unexpected(status.error());
    }
    Driving = true;
    PendingUpdate.reset();
    ++UpdateSequence;
    auto transaction = std::make_unique<UpdateTransaction>(std::move(source), GroupListener.lock());
    auto groups = UpdateGroup::Partition(Records, transaction->Source, transaction->Host.get());
    for (auto& group : groups)
    {
        if (auto result = group->Prepare(Graph, transaction->Source, reason, Listeners, transaction->Host.get());
            !result)
        {
            if (!transaction->Failure)
            {
                transaction->Failure = result.error();
            }
            {
                const std::scoped_lock lock(Records.Gate->Mutex);
                group->RejectLocked(Records);
            }
            group.reset();
            continue;
        }
        transaction->Groups.push_back(std::move(group));
    }
    if (transaction->Failure && transaction->Groups.empty())
    {
        const auto error = *transaction->Failure;
        transaction.reset();
        Driving = false;
        return std::unexpected(error);
    }
    PendingUpdate = std::move(transaction);
    UpdateTicket ticket;
    ticket.Gate = Records.Gate;
    ticket.Attempt = UpdateSequence;
    Driving = false;
    return ticket;
}

Status RequestTable::FinishUpdate(const UpdateTicket& ticket, bool commit)
{
    if (auto status = CheckUpdate(); !status)
    {
        return status;
    }
    if (!PendingUpdate || ticket.Gate.lock() != Records.Gate || ticket.Attempt != UpdateSequence)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    Driving = true;
    auto transaction = std::move(PendingUpdate);
    Status status;
    if (commit)
    {
        // 旧目录的最后一份后端与代码保护必须在锁外释放。
        const auto previous = Records.Sources;
        const auto fallback = Records.Config.Source;
        if (transaction->Failure)
        {
            status = std::unexpected(*transaction->Failure);
        }
        for (const auto& group : transaction->Groups)
        {
            auto result = group->Validate();
            {
                const std::scoped_lock lock(Records.Gate->Mutex);
                if (result)
                {
                    result = group->PublishLocked(Graph, transaction->Source);
                }
                if (!result)
                {
                    if (status)
                    {
                        status = result;
                    }
                    group->RejectLocked(Records);
                    continue;
                }
                Records.Config.Source = transaction->Source;
            }
            group->Commit();
            {
                const std::scoped_lock lock(Records.Gate->Mutex);
                Records.Gate->Publishing = false;
            }
            Graph.Prune();
            group->Notify();
            PG_CHECK(Records.Collect(), "Only the host may collect retired assets");
        }
    }
    transaction.reset();
    Driving = false;
    return status;
}
} // namespace pg::asset::detail
