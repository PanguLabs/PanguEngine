#pragma once
#include <AssetBudget.h>
#include <AssetHandle.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>

namespace pg::asset::detail
{
class RecordTable;
struct UpdateBudget;
struct ReservationPlan
{
    RecordKey Token;
    std::uint64_t ResidentBytes{};
    std::uint64_t ScratchBytes{};
    std::uint64_t BlockBytes{};
    module::ModuleId Provider{};
};

// 相同保护和压力下，宿主逐帧检查不会重新发起同一笔准入。
struct DeniedPlan
{
    std::uint64_t Resident{};
    std::uint64_t Projected{};
    std::uint64_t Scratch{};
    std::uint64_t Block{};
    std::uint64_t Used{};
    std::uint64_t Reserved{};
    std::uint64_t Reclaimable{};
    [[nodiscard]] bool Fits(std::uint64_t limit, std::uint64_t residentLimit) const noexcept;
    bool operator==(const DeniedPlan&) const = default;
};

struct BudgetState
{
    std::shared_ptr<RecordGate> Gate;
    AssetStats Stats;
    // 物理块可能比读取票据和尝试活得更久。只记录归属，不保活存储。
    std::map<const LoadBudget*, DrainBlocker> Blocks;
};

// 只有宿主凭证可提交。解码和暂存对象只共享分配寿命，直到最后一次底层访问结束。
struct LoadBudget
{
    LoadBudget(std::shared_ptr<BudgetState> state, ReservationPlan plan);
    ~LoadBudget();
    LoadBudget(const LoadBudget&) = delete;
    LoadBudget& operator=(const LoadBudget&) = delete;
    LoadBudget(LoadBudget&&) = delete;
    LoadBudget& operator=(LoadBudget&&) = delete;
    std::shared_ptr<BudgetState> State;
    ReservationPlan Plan;
    std::shared_ptr<UpdateBudget> Update;
    void AddTime(std::chrono::nanoseconds AssetStats::* stage, std::chrono::steady_clock::duration duration) const;
};

struct PG_ASSET_API Charge
{
    ~Charge() = default;
    Charge(const Charge&) = delete;
    Charge& operator=(const Charge&) = delete;
    Charge(Charge&&) = delete;
    Charge& operator=(Charge&&) = delete;
    Charge(std::shared_ptr<BudgetState> state, ReservationPlan plan);
    void AddTime(std::chrono::nanoseconds AssetStats::* stage, std::chrono::steady_clock::duration duration) const;
    [[nodiscard]] Result<std::unique_ptr<Charge>> TakeBlock(std::uint64_t size, const Charge* shared);

private:
    friend class RequestTable;
    friend class BudgetLedger;
    friend class UpdateGroup;
    friend class RecordTable;
    friend class pg::asset::LoaderLease;
    std::shared_ptr<LoadBudget> Data;
};
using Reservation = std::unique_ptr<Charge>;

class PG_ASSET_API BudgetLedger final
{
public:
    explicit BudgetLedger(std::shared_ptr<RecordGate> gate);
    [[nodiscard]] Result<Reservation> Reserve(const ReservationPlan& plan);
    [[nodiscard]] Status Recheck(const Reservation& reservation);
    // 宿主取消最后一路需求时，立即解绑记录，原预留直到在途解码和暂存对象释放后才返还。
    void Abandon(const Reservation& reservation);
    // 解码扩大暂存或最终常驻之前，先按新上界补足差额。
    [[nodiscard]] Status Grow(const Reservation& reservation, std::uint64_t resident, std::uint64_t scratch = 0);

private:
    friend class RecordTable;
    friend class Residency;
    friend class RequestTable;
    friend class UpdateGroup;
    [[nodiscard]] Result<Reservation> ReserveUpdate(std::shared_ptr<UpdateBudget> group, ProductId id,
                                                    module::ModuleId provider, Footprint estimate, std::uint64_t block);
    [[nodiscard]] Status CheckUpdateLocked(const UpdateBudget& group, const ReservationPlan& plan,
                                           std::uint64_t previous);
    [[nodiscard]] Status SealUpdate(const Reservation& charge, std::uint64_t actual);
    void TransferLocked(const Reservation& charge);
    friend PG_ASSET_API Status GrowLoaderBudget(const std::shared_ptr<LoadBudget>& budget, Footprint required) noexcept;
    [[nodiscard]] Status CheckLocked(Record& record, const ReservationPlan& plan, std::uint64_t previous,
                                     std::uint64_t projected);
    [[nodiscard]] Status CommitLocked(Record& record, const Reservation& reservation, std::uint64_t actual);
    [[nodiscard]] Status GrowLocked(LoadBudget& budget, std::uint64_t resident, std::uint64_t scratch);
    std::shared_ptr<BudgetState> State;
};

void Accumulate(std::uint64_t& total, std::uint64_t amount = 1);
} // namespace pg::asset::detail
