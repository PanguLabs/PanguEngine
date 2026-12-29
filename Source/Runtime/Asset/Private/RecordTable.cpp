#include "RecordTable.h"
#include "AssetSourceAccess.h"
#include "BudgetLedger.h"
#include "LoadAttempt.h"
#include "Payload.h"
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetSource.h>
#include <Check.h>
#include <Result.h>
#include <TaskError.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

namespace pg::asset::detail
{
namespace
{
constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
}

RecordSnapshot Record::Inspect() const noexcept
{
    auto result = Counts;
    if (Current && !InFlight && result.External == 0 && result.Requests == 0 && result.Dependencies == 0)
    {
        result.State = RecordState::kIdle;
    }
    return result;
}

RecordTable::RecordTable(ManagerDesc desc)
    : Host(std::this_thread::get_id())
    , Config(std::move(desc))
    , Gate(std::make_shared<RecordGate>())
    , Ledger(Gate)
{
    Gate->Table = this;
    Ledger.State->Stats.Domain = Config.Domain;
    Ledger.State->Stats.InitialBatch = AssetSourceAccess::Batch(Config.Source).Value;
    for (const auto& [id, _] : AssetSourceAccess::Products(Config.Source))
    {
        Sources.emplace(id, Config.Source);
    }
}
const AssetSource& RecordTable::SourceFor(ProductId id) const
{
    const auto it = Sources.find(id);
    return it == Sources.end() ? Config.Source : it->second;
}
const ProductInfo* RecordTable::FindProduct(ProductId id) const
{
    const auto it = Sources.find(id);
    return it == Sources.end() ? nullptr : it->second.FindProduct(id);
}

RecordTable::~RecordTable()
{
    PG_CHECK(CheckHost(), "AssetManager must be destroyed on the host");
    {
        const std::scoped_lock lock(Gate->Mutex);
        Gate->Table = nullptr;
        for (const auto& slot : Slots)
        {
            PG_CHECK(slot->Counts.External == 0, "AssetManager must outlive external handles");
            if (slot->Current)
            {
                Retired.push_back(std::move(slot->Current));
            }
        }
    }
    PG_CHECK(Collect() && Retired.empty(), "AssetManager must outlive outstanding borrows and dependency captures");
}

Status RecordTable::CheckHost() const
{
    if (Host != std::this_thread::get_id())
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    return {};
}

Record* RecordTable::Find(const RecordKey& token) const
{
    if (token.Domain != Config.Domain || token.Gate.lock() != Gate || token.Slot >= Slots.size())
    {
        return nullptr;
    }
    auto& record = *Slots.at(token.Slot);
    if (record.Key.Id != token.Id || record.Key.Generation != token.Generation ||
        record.Counts.State == RecordState::kRetiring)
    {
        return nullptr;
    }
    return &record;
}

Record* RecordTable::Find(ProductId id) const
{
    const auto found = Index.find(id);
    return found == Index.end() ? nullptr : Slots.at(found->second).get();
}

bool RecordTable::Matches(std::string_view kind, const std::type_info& type) const
{
    const auto found = std::ranges::find(Config.Types, kind, &AssetTypeRegistration::Kind);
    return found != Config.Types.end() && found->Type == std::type_index(type);
}

RecordSnapshot RecordTable::Inspect(ProductId id) const
{
    const std::scoped_lock lock(Gate->Mutex);
    const auto* record = Find(id);
    return record != nullptr ? record->Inspect() : RecordSnapshot{};
}

std::size_t RecordTable::LiveProducts() const
{
    const std::scoped_lock lock(Gate->Mutex);
    return Index.size();
}

Result<RecordKey> RecordTable::Begin(ProductId id)
{
    if (const auto host = CheckHost(); !host)
    {
        return std::unexpected(host.error());
    }
    const std::scoped_lock lock(Gate->Mutex);
    return BeginLocked(id);
}

Result<RecordKey> RecordTable::BeginLocked(ProductId id)
{
    if (Gate->Table == nullptr || Gate->Closing || Blocked.contains(id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    const auto* product = FindProduct(id);
    if (product == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    if (auto* existing = Find(id))
    {
        if (existing->Counts.State == RecordState::kLoading)
        {
            return std::unexpected(MakeAssetError(AssetError::kBusy));
        }
        if (!existing->Current)
        {
            existing->Counts.State = RecordState::kLoading;
        }
        return existing->Key;
    }
    if (Free.empty())
    {
        if (Slots.size() == Slots.max_size())
        {
            return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
        }
        Free.push_back(Slots.size());
        auto slot = std::make_unique<Record>();
        slot->Table = this;
        Slots.push_back(std::move(slot));
    }
    const auto index = Free.back();
    Free.pop_back();
    auto& slot = *Slots.at(index);
    // 到达最大 Generation 的槽不会回到 Free，旧借用只引用独立的载荷版本。
    slot.Key = {.Gate = Gate, .Id = id, .Domain = Config.Domain, .Slot = index, .Generation = slot.Key.Generation + 1};
    slot.Denied.reset();
    slot.InFlight = false;
    slot.Attempt = 0;
    slot.PendingAttempt = 0;
    slot.LastUse = 0;
    slot.Kind = product->Kind;
    slot.Counts = {.State = RecordState::kLoading, .Slot = index, .Generation = slot.Key.Generation};
    Index.emplace(id, index);
    return slot.Key;
}

Status RecordTable::Fail(const RecordKey& token)
{
    if (const auto host = CheckHost(); !host)
    {
        return host;
    }
    const std::scoped_lock lock(Gate->Mutex);
    auto* record = Find(token);
    if (record == nullptr || record->Counts.State != RecordState::kLoading)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    record->Counts.State = RecordState::kFailed;
    return {};
}

Result<HardDependencies> RecordTable::Capture(const RecordKey& token)
{
    if (const auto host = CheckHost(); !host)
    {
        return std::unexpected(host.error());
    }
    // 失败也须先解锁再归还已取得的子版本。
    HardDependencies children;
    const std::scoped_lock lock(Gate->Mutex);
    if (Gate->Table == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    const auto* parent = Find(token);
    if (parent == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    children.Parent = token;
    std::set<ProductId> seen;
    for (const auto& edge : FindProduct(token.Id)->Dependencies)
    {
        if (edge.Load != LoadPolicy::kHard || !seen.insert(edge.Id).second)
        {
            continue;
        }
        const auto* child = Find(edge.Id);
        if (child == nullptr || child == parent || !child->Current || edge.Kind != child->Kind)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        if (auto status = children.BindLocked(*child->Current); !status)
        {
            return std::unexpected(status.error());
        }
    }
    if (children.Reaches(*parent))
    {
        return std::unexpected(MakeAssetError(AssetError::kDependencyCycle));
    }
    return children;
}

Status RecordTable::Commit(const RecordKey& token, PreparedPayload prepared, HardDependencies captured,
                           Reservation reservation, LoadAttempt* attempt)
{
    // 参数析构次序不保证跨平台一致。拒绝提交时先解锁，父析构重入回收期间仍须保护子版本。
    const auto start = std::chrono::steady_clock::now();
    const auto held = std::move(reservation);
    auto children = std::move(captured);
    auto value = std::move(prepared);
    if (const auto host = CheckHost(); !host)
    {
        return host;
    }
    std::unique_lock lock(Gate->Mutex);
    if (Gate->Table == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    auto* record = Find(token);
    if (record == nullptr || record != Find(children.Parent) || record->Counts.State == RecordState::kFailed)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    if (value.Type() == nullptr || !Matches(record->Kind, *value.Type()))
    {
        return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
    }
    if (record->Counts.Revision == kMax)
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    for (const auto& pin : children.Pins)
    {
        if (pin->Owner->Current.get() != pin.get())
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
    }
    auto& budget = value.Object.get_deleter().Budget;
    if (attempt != nullptr && !attempt->ValidLocked(*record))
    {
        return std::unexpected(MakeAssetError(AssetError::kCancelled));
    }
    if (budget && (!held || budget != held->Data))
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    if (auto status = Ledger.CommitLocked(*record, held, value.Size()); !status)
    {
        return status;
    }
    // held 仍在锁外持有，解除暂存绑定不会触发锁内终结。
    budget.reset();
    const bool replacing = record->Current != nullptr;
    if (replacing)
    {
        Retired.push_back(std::move(record->Current));
    }
    record->Current = std::make_unique<PayloadVersion>(*record, std::move(children), std::move(value));
    ++record->Counts.Revision;
    record->Counts.State = RecordState::kReady;
    if (attempt != nullptr)
    {
        record->Attempt = attempt->Report.Attempt;
        attempt->PublishLocked(*record);
    }
    Touch(*record);
    lock.unlock();
    held->AddTime(&AssetStats::CommitTime, std::chrono::steady_clock::now() - start);
    if (replacing)
    {
        return Collect();
    }
    return {};
}

Status RecordTable::Retire(ProductId id)
{
    if (const auto host = CheckHost(); !host)
    {
        return host;
    }
    const std::scoped_lock lock(Gate->Mutex);
    auto* record = Find(id);
    if (record == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    if (record->InFlight || record->Counts.External != 0 || record->Counts.Requests != 0 ||
        record->Counts.Dependencies != 0 || record->Counts.State == RecordState::kLoading)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    RetireLocked(*record);
    return {};
}

void RecordTable::RetireLocked(Record& record)
{
    record.Counts.State = RecordState::kRetiring;
    Index.erase(record.Key.Id);
    if (record.Current)
    {
        Retired.push_back(std::move(record.Current));
    }
    if (record.Key.Generation < kMax)
    {
        Free.push_back(record.Key.Slot);
    }
}

Status RecordTable::Collect(std::uint64_t* released)
{
    if (const auto host = CheckHost(); !host)
    {
        return host;
    }
    const auto nested = std::exchange(Collecting, true);
    std::vector<AssetSource> sources;
    {
        const std::scoped_lock lock(Gate->Mutex);
        for (auto it = Origins.begin(); it != Origins.end();)
        {
            if (it->second.Borrows == 0)
            {
                sources.push_back(std::move(it->second.Source));
                it = Origins.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    sources.clear();
    for (;;)
    {
        std::unique_ptr<PayloadVersion> garbage;
        {
            const std::scoped_lock lock(Gate->Mutex);
            const auto ready = std::ranges::find_if(Retired, [](const auto& item)
                                                    { return item->Borrows == 0 && item->Parents == 0; });
            if (ready == Retired.end())
            {
                Collecting = nested;
                return {};
            }
            garbage = std::move(*ready);
            *ready = std::move(Retired.back());
            Retired.pop_back();
        }
        // 父析构可重入回收。待子保护也已归还，再核销本版本的实际字节。
        const auto bytes = garbage->Value.Size();
        garbage.reset();
        const std::scoped_lock lock(Gate->Mutex);
        Ledger.State->Stats.ResidentBytes -= bytes;
        if (released != nullptr)
        {
            Accumulate(*released, bytes);
        }
    }
}

void RecordTable::Touch(Record& record)
{
    Accumulate(UseSequence);
    record.LastUse = UseSequence;
}

Result<bool> RecordTable::Acquire(Record& record, std::string_view kind, const std::type_info& type, External* acquire)
{
    if (Gate->Closing || Blocked.contains(record.Key.Id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (Gate->Publishing)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (record.Kind != kind || !Matches(kind, type))
    {
        return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
    }
    if (!record.Current)
    {
        return false;
    }
    if (record.Counts.External == kMax)
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    if (acquire != nullptr)
    {
        Touch(record);
        Accumulate(Ledger.State->Stats.Hits);
        ++record.Counts.External;
        acquire->reset(&record);
    }
    return true;
}

Result<bool> RecordTable::Resolve(ProductId id, std::string_view kind, const std::type_info& type, RecordKey& cache,
                                  External* acquire)
{
    const std::scoped_lock lock(Gate->Mutex);
    if (Gate->Table == nullptr || Gate->Closing || Blocked.contains(id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (id == ProductId{})
    {
        return false;
    }
    auto* record = cache.Id == id ? Find(cache) : nullptr;
    if (record == nullptr)
    {
        record = Find(id);
    }
    if (record != nullptr)
    {
        cache = record->Key;
        return Acquire(*record, kind, type, acquire);
    }
    const auto* product = FindProduct(id);
    if (Rejected.contains(id))
    {
        return std::unexpected(MakeAssetError(AssetError::kNotAdmitted));
    }
    const auto* external = Config.Source.FindExternal(id);
    if ((product != nullptr || external != nullptr) &&
        ((product != nullptr ? product->Kind : external->Kind) != kind || !Matches(kind, type)))
    {
        return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
    }
    return false;
}

RecordKey KeyOf(const Record* record) noexcept { return record != nullptr ? record->Key : RecordKey{}; }

Result<External> Promote(const RecordKey& key, std::string_view kind, const std::type_info& type)
{
    External held;
    if (key.Generation == 0)
    {
        return held;
    }
    const auto gate = key.Gate.lock();
    if (!gate)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    const std::scoped_lock lock(gate->Mutex);
    auto* table = gate->Table;
    if (table == nullptr || gate->Closing || table->Blocked.contains(key.Id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (auto* record = table->Find(key))
    {
        if (auto result = table->Acquire(*record, kind, type, &held); !result)
        {
            return std::unexpected(result.error());
        }
    }
    return held;
}

void ReleaseExternal::operator()(Record* record) const noexcept
{
    const std::scoped_lock lock(record->Table->Gate->Mutex);
    --record->Counts.External;
}
} // namespace pg::asset::detail
