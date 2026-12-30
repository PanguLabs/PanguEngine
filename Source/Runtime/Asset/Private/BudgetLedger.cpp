#include "BudgetLedger.h"
#include "Payload.h"
#include "RecordTable.h"
#include "Retirement.h"
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>

namespace pg::asset::detail
{
namespace
{
constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();

// 仅对已接纳且总和已受检的预留调用。
std::uint64_t Size(const ReservationPlan& plan) { return plan.ResidentBytes + plan.ScratchBytes + plan.BlockBytes; }
} // namespace

void Accumulate(std::uint64_t& total, std::uint64_t amount) { total += std::min(kMax - total, amount); }

Charge::Charge(std::shared_ptr<BudgetState> state, ReservationPlan plan)
    : Data(std::make_shared<LoadBudget>(std::move(state), std::move(plan)))
{
}

LoadBudget::LoadBudget(std::shared_ptr<BudgetState> state, ReservationPlan plan)
    : State(std::move(state))
    , Plan(std::move(plan))
{
}
LoadBudget::~LoadBudget()
{
    const std::scoped_lock lock(State->Gate->Mutex);
    State->Stats.ReservedBytes -= Size(Plan);
    State->Blocks.erase(this);
    if (const auto* table = State->Gate->Table; table != nullptr && Plan.Token.Generation != 0)
    {
        if (auto* record = table->Find(Plan.Token))
        {
            record->InFlight = false;
            if (record->Counts.State == RecordState::kLoading)
            {
                record->Counts.State = RecordState::kUnloaded;
            }
        }
    }
}

void Charge::AddTime(std::chrono::nanoseconds AssetStats::* stage, std::chrono::steady_clock::duration duration) const
{
    Data->AddTime(stage, duration);
}

void LoadBudget::AddTime(std::chrono::nanoseconds AssetStats::* stage,
                         std::chrono::steady_clock::duration duration) const
{
    const std::scoped_lock lock(State->Gate->Mutex);
    if (stage == &AssetStats::ReadTime)
    {
        Accumulate(State->Stats.PhysicalReads);
    }
    else if (stage == &AssetStats::VerifyTime)
    {
        Accumulate(State->Stats.HashChecks);
    }
    else if (stage == &AssetStats::DecodeTime)
    {
        Accumulate(State->Stats.Decodes);
    }
    auto& total = State->Stats.*stage;
    total += std::min(std::chrono::nanoseconds::max() - total,
                      std::chrono::duration_cast<std::chrono::nanoseconds>(duration));
}

Result<Reservation> Charge::TakeBlock(std::uint64_t size, const Charge* shared)
{
    const auto& state = Data->State;
    const std::scoped_lock lock(state->Gate->Mutex);
    auto& plan = Data->Plan;
    const bool joining = shared != nullptr && shared->Data->State == state;
    if ((!Data->Update && plan.Token.Generation == 0) || (shared != nullptr && !joining) ||
        (plan.BlockBytes != size && (!joining || plan.BlockBytes != 0)))
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    const auto held = std::exchange(plan.BlockBytes, 0);
    if (joining)
    {
        state->Stats.ReservedBytes -= held;
        return Reservation{};
    }
    // 直接移交给底层存储，切分期间总额保持不变。
    ReservationPlan block;
    block.BlockBytes = size;
    auto heldBlock = std::make_unique<Charge>(state, std::move(block));
    state->Blocks.emplace(heldBlock->Data.get(), DrainBlocker{
                                                     .Id = plan.Token.Id,
                                                     .Provider = plan.Provider,
                                                     .Holder = DrainHolder::kBlock,
                                                     .Count = 1,
                                                     .Bytes = size,
                                                 });
    return heldBlock;
}

BudgetLedger::BudgetLedger(std::shared_ptr<RecordGate> gate)
    : State(std::make_shared<BudgetState>(std::move(gate), AssetStats{}))
{
}

bool DeniedPlan::Fits(std::uint64_t limit, std::uint64_t residentLimit) const noexcept
{
    const auto used = Used + Reserved;
    const auto post = Used - Reclaimable;
    // 逐项检查剩余额度，不计算可能溢出的请求总和或 R+B。
    const auto available = limit - std::min(limit, used);
    return used <= limit && Block <= available && Scratch <= available - Block &&
           Resident <= available - Block - Scratch && post <= residentLimit && Projected <= residentLimit - post;
}

Status BudgetLedger::CheckLocked(Record& record, const ReservationPlan& plan, std::uint64_t previous,
                                 std::uint64_t projected)
{
    auto& stats = State->Stats;
    const auto& limits = record.Table->Config.Limits;
    const auto& old = record.Current;
    const auto release = old && old->Borrows == 0 && old->Parents == 0 ? old->Value.Size() : 0;
    const auto reserved = stats.ReservedBytes - previous;
    const DeniedPlan request{
        .Resident = plan.ResidentBytes,
        .Projected = projected,
        .Scratch = plan.ScratchBytes,
        .Block = plan.BlockBytes,
        .Used = stats.ResidentBytes,
        .Reserved = reserved,
        .Reclaimable = release,
    };
    if (record.Denied == request)
    {
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    Accumulate(stats.AdmissionAttempts);
    const auto limit = limits.Resident + (old ? std::min(limits.Hard - limits.Resident, limits.ReplacementExtra) : 0);
    if (!request.Fits(limit, limits.Resident))
    {
        const auto post = stats.ResidentBytes - release;
        stats.LastRequired = plan.ResidentBytes;
        Accumulate(stats.LastRequired, plan.ScratchBytes);
        Accumulate(stats.LastRequired, plan.BlockBytes);
        stats.LastAvailable = limit - std::min(limit, stats.ResidentBytes + reserved);
        if (post > limits.Resident || projected > limits.Resident - post)
        {
            stats.LastRequired = projected;
            stats.LastAvailable = limits.Resident - std::min(limits.Resident, post);
        }
        record.Denied = request;
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    record.Denied.reset();
    return {};
}

Result<Reservation> BudgetLedger::Reserve(const ReservationPlan& plan)
{
    const std::scoped_lock lock(State->Gate->Mutex);
    const auto* table = State->Gate->Table;
    auto* record = table != nullptr ? table->Find(plan.Token) : nullptr;
    if (record == nullptr || record->Counts.State == RecordState::kFailed)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    if (record->InFlight)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (auto checked = CheckLocked(*record, plan, 0, plan.ResidentBytes); !checked)
    {
        if (!record->Current)
        {
            record->Counts.State = RecordState::kUnloaded;
        }
        return std::unexpected(checked.error());
    }
    record->InFlight = true;
    if (!record->Current)
    {
        record->Counts.State = RecordState::kLoading;
    }
    auto& stats = State->Stats;
    Accumulate(stats.CpuReservations);
    stats.ReservedBytes += Size(plan);
    stats.PeakBytes = std::max(stats.PeakBytes, stats.ResidentBytes + stats.ReservedBytes);
    return std::make_unique<Charge>(State, plan);
}

Status BudgetLedger::Recheck(const Reservation& reservation) { return Grow(reservation, 0); }

void BudgetLedger::Abandon(const Reservation& reservation)
{
    const std::scoped_lock lock(State->Gate->Mutex);
    if (!reservation || reservation->Data->State != State || State->Gate->Table == nullptr)
    {
        return;
    }
    auto& token = reservation->Data->Plan.Token;
    if (auto* record = State->Gate->Table->Find(token))
    {
        record->InFlight = false;
        if (record->Counts.State == RecordState::kLoading)
        {
            record->Counts.State = RecordState::kUnloaded;
        }
    }
    token = {};
}

Status BudgetLedger::Grow(const Reservation& reservation, std::uint64_t resident, std::uint64_t scratch)
{
    if (!reservation || reservation->Data->State != State)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    return GrowLoaderBudget(reservation->Data, {.ResidentBytes = resident, .ScratchBytes = scratch});
}

Status GrowLoaderBudget(const std::shared_ptr<LoadBudget>& budget, Footprint required) noexcept
{
    if (!budget)
    {
        return {};
    }
    const std::scoped_lock lock(budget->State->Gate->Mutex);
    auto* table = budget->State->Gate->Table;
    if (table == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    auto& ledger = table->Budget();
    return ledger.GrowLocked(*budget, required.ResidentBytes, required.ScratchBytes);
}

Status BudgetLedger::GrowLocked(LoadBudget& budget, std::uint64_t resident, std::uint64_t scratch)
{
    auto plan = budget.Plan;
    plan.ResidentBytes = std::max(plan.ResidentBytes, resident);
    plan.ScratchBytes = std::max(plan.ScratchBytes, scratch);
    const auto previous = Size(budget.Plan);
    if (budget.Update)
    {
        if (auto result = CheckUpdateLocked(*budget.Update, plan, previous); !result)
        {
            return result;
        }
    }
    else
    {
        auto* record = State->Gate->Table->Find(plan.Token);
        if (record == nullptr || !record->InFlight || record->Counts.State == RecordState::kFailed)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
        if (auto status = CheckLocked(*record, plan, previous, plan.ResidentBytes); !status)
        {
            return status;
        }
    }
    auto& stats = State->Stats;
    stats.ReservedBytes += Size(plan) - previous;
    stats.PeakBytes = std::max(stats.PeakBytes, stats.ResidentBytes + stats.ReservedBytes);
    budget.Plan = std::move(plan);
    return {};
}

Status BudgetLedger::CommitLocked(Record& record, const Reservation& reservation, std::uint64_t actual)
{
    if (!reservation || reservation->Data->State != State ||
        record.Table->Find(reservation->Data->Plan.Token) != &record)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    auto& plan = reservation->Data->Plan;
    // 实际载荷必须在分配前已获准。保留原预留检查峰值，提交后只计实占。
    if (actual > plan.ResidentBytes)
    {
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    if (auto status = CheckLocked(record, plan, Size(plan), actual); !status)
    {
        return status;
    }
    auto& stats = State->Stats;
    stats.ReservedBytes -= Size(plan);
    stats.ResidentBytes += actual;
    plan = {};
    record.InFlight = false;
    return {};
}
Status BudgetLedger::CheckUpdateLocked(const UpdateBudget& group, const ReservationPlan& plan, std::uint64_t previous)
{
    auto& stats = State->Stats;
    const auto& records = *State->Gate->Table;
    const auto& limits = records.Config.Limits;
    const auto ceiling = limits.Resident + std::min(limits.Hard - limits.Resident, limits.ReplacementExtra);
    const auto used = stats.ResidentBytes + stats.ReservedBytes - previous;
    const auto available = ceiling - std::min(ceiling, used);
    const auto post = stats.ResidentBytes - group.ReclaimableLocked(records);
    const auto remaining = limits.Resident - std::min(limits.Resident, post);
    Accumulate(stats.AdmissionAttempts);
    if (post > limits.Resident || group.Prepared > remaining || plan.ResidentBytes > remaining - group.Prepared)
    {
        stats.LastRequired = group.Prepared;
        Accumulate(stats.LastRequired, plan.ResidentBytes);
        stats.LastAvailable = remaining;
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    if (used > ceiling || plan.BlockBytes > available || plan.ScratchBytes > available - plan.BlockBytes ||
        plan.ResidentBytes > available - plan.BlockBytes - plan.ScratchBytes)
    {
        stats.LastRequired = plan.BlockBytes;
        Accumulate(stats.LastRequired, plan.ScratchBytes);
        Accumulate(stats.LastRequired, plan.ResidentBytes);
        stats.LastAvailable = available;
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    return {};
}

Result<Reservation> BudgetLedger::ReserveUpdate(std::shared_ptr<UpdateBudget> group, ProductId id,
                                                module::ModuleId provider, Footprint estimate, std::uint64_t block)
{
    const std::scoped_lock lock(State->Gate->Mutex);
    const ReservationPlan plan{
        .Token = {.Gate = {}, .Id = id},
        .ResidentBytes = estimate.ResidentBytes,
        .ScratchBytes = estimate.ScratchBytes,
        .BlockBytes = block,
        .Provider = provider,
    };
    if (auto status = CheckUpdateLocked(*group, plan, 0); !status)
    {
        return std::unexpected(status.error());
    }
    auto charge = std::make_unique<Charge>(State, plan);
    charge->Data->Update = std::move(group);
    auto& stats = State->Stats;
    Accumulate(stats.CpuReservations);
    stats.ReservedBytes += Size(plan);
    stats.PeakBytes = std::max(stats.PeakBytes, stats.ResidentBytes + stats.ReservedBytes);
    return charge;
}

Status BudgetLedger::SealUpdate(const Reservation& charge, std::uint64_t actual)
{
    const std::scoped_lock lock(State->Gate->Mutex);
    auto& budget = *charge->Data;
    if (actual > budget.Plan.ResidentBytes)
    {
        return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
    }
    // Finalize 已销毁解码临时量。物理块另有独立凭证，保留至最后一次底层访问。
    State->Stats.ReservedBytes -= Size(budget.Plan) - actual;
    budget.Plan = {.Token = RecordKey(), .ResidentBytes = actual};
    budget.Update->Prepared += actual;
    return {};
}

void BudgetLedger::TransferLocked(const Reservation& charge)
{
    auto& budget = *charge->Data;
    State->Stats.ReservedBytes -= budget.Plan.ResidentBytes;
    State->Stats.ResidentBytes += budget.Plan.ResidentBytes;
    budget.Plan = {};
    budget.Update.reset();
}
} // namespace pg::asset::detail
