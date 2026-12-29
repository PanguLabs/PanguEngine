#pragma once
#include "BudgetLedger.h"
#include "Payload.h"
#include <AssetBudget.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <typeinfo>
#include <vector>

namespace pg::asset::detail
{
class LoadAttempt;
class LoadGraph;
enum class RecordState : std::uint8_t
{
    kUnloaded,
    kLoading,
    kReady,
    kIdle,
    kFailed,
    kRetiring,
};

struct RecordSnapshot
{
    RecordState State{};
    std::size_t Slot{};
    std::uint64_t Generation{};
    std::uint64_t Revision{};
    std::uint64_t External{};
    std::uint64_t Requests{};
    std::uint64_t Dependencies{};
    task::Priority EffectivePriority{task::Priority::kNormal};
};

// 外部弱观察只接触这道门。管理器析构与提升互斥，最后一次失败提升不会把宿主资源带到 Worker。
struct RecordGate
{
    std::mutex Mutex;
    RecordTable* Table{};
    std::uint64_t Submitted{};
    bool Publishing{};
    bool Closing{};
};

// 借用归还可能发生在 Worker，来源后端和代码保护统一由宿主销毁。
struct BorrowOrigin
{
    AssetSource Source;
    std::uint64_t Borrows{};
};

struct Record
{
    RecordTable* Table{};
    RecordKey Key;
    std::string Kind;
    RecordSnapshot Counts;
    bool InFlight{};
    std::uint64_t Attempt{};
    std::uint64_t PendingAttempt{};
    std::uint64_t LastUse{};
    std::optional<DeniedPlan> Denied;
    std::unique_ptr<PayloadVersion> Current;
    [[nodiscard]] RecordSnapshot Inspect() const noexcept;
};

class PG_ASSET_API RecordTable final
{
public:
    explicit RecordTable(ManagerDesc desc);
    ~RecordTable();
    RecordTable(const RecordTable&) = delete;
    RecordTable& operator=(const RecordTable&) = delete;
    RecordTable(RecordTable&&) = delete;
    RecordTable& operator=(RecordTable&&) = delete;
    [[nodiscard]] static RecordTable& Of(AssetManager& manager) noexcept { return *manager.Records; }

    // 宿主写入。Begin 固定记录存活期，Capture 后在锁外执行领域 Finalize。
    [[nodiscard]] Result<RecordKey> Begin(ProductId id);
    [[nodiscard]] Status Fail(const RecordKey& token);
    [[nodiscard]] Result<HardDependencies> Capture(const RecordKey& token);
    [[nodiscard]] Status Commit(const RecordKey& token, PreparedPayload prepared, HardDependencies captured,
                                Reservation reservation, LoadAttempt* attempt = nullptr);
    [[nodiscard]] Status Retire(ProductId id);
    [[nodiscard]] Status Collect(std::uint64_t* released = nullptr);
    [[nodiscard]] BudgetLedger& Budget() noexcept { return Ledger; }
    [[nodiscard]] Result<std::uint64_t> TrimIdle(std::uint64_t target);
    [[nodiscard]] AssetStats Inspect() const;

    [[nodiscard]] RecordSnapshot Inspect(ProductId id) const;
    [[nodiscard]] std::size_t LiveProducts() const;
    [[nodiscard]] Result<bool> Resolve(ProductId id, std::string_view kind, const std::type_info& type,
                                       RecordKey& cache, External* acquire);

private:
    friend class BudgetLedger;
    friend class UpdateGroup;
    friend struct UpdateBudget;
    friend struct LoadPlan;
    friend struct ReleaseIdentity;
    friend class HardDependencies;
    friend PG_ASSET_API Result<std::uint64_t> RevisionOf(const Record* record);
    [[nodiscard]] const AssetSource& SourceFor(ProductId id) const;
    [[nodiscard]] const ProductInfo* FindProduct(ProductId id) const;
    friend class LoadAttempt;
    friend class LoadGraph;
    friend class RequestTable;
    friend class pg::asset::AssetLoadHandle;
    friend struct LoadBudget;
    friend class Residency;
    void RetireLocked(Record& record);
    [[nodiscard]] std::set<ProductId> BlockLoaderLocked(module::ModuleId provider);
    void DrainRecords(const std::set<ProductId>* affected, module::ModuleId provider, DrainReport& report);
    std::set<ProductId> Blocked;
    bool Collecting{};
    void Touch(Record& record);
    friend struct ReleaseExternal;
    friend struct ReleaseBorrow;
    friend struct ReleaseDependency;
    friend PG_ASSET_API Result<External> Promote(const RecordKey& key, std::string_view kind,
                                                 const std::type_info& type);
    friend PG_ASSET_API Result<Borrowed> PinCurrent(const Record* record, std::string_view kind,
                                                    const std::type_info& type);
    [[nodiscard]] Status CheckHost() const;
    [[nodiscard]] Result<RecordKey> BeginLocked(ProductId id);
    [[nodiscard]] Record* Find(const RecordKey& token) const;
    [[nodiscard]] Record* Find(ProductId id) const;
    [[nodiscard]] bool Matches(std::string_view kind, const std::type_info& type) const;
    [[nodiscard]] Result<bool> Acquire(Record& record, std::string_view kind, const std::type_info& type,
                                       External* acquire);
    std::thread::id Host;
    ManagerDesc Config;
    // 分组失败时保留对应产品已接纳的来源，Config.Source 仅为外部声明和缺失产品提供目录上下文。
    std::map<ProductId, AssetSource> Sources;
    std::set<ProductId> Rejected;
    std::map<std::uint64_t, BorrowOrigin> Origins;
    std::shared_ptr<RecordGate> Gate;
    BudgetLedger Ledger;
    std::uint64_t UseSequence{};
    std::map<ProductId, std::size_t> Index;
    std::vector<std::unique_ptr<Record>> Slots;
    std::vector<std::size_t> Free;
    std::vector<std::unique_ptr<PayloadVersion>> Retired;
};
} // namespace pg::asset::detail
