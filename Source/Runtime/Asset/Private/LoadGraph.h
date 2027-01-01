#pragma once
#include "IoDispatcher.h"
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetSource.h>
#include <Result.h>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <vector>

namespace pg::asset::detail
{
class RecordTable;
struct LoadRequest;
class LoadAttempt;
using Waiters = std::vector<std::shared_ptr<LoadRequest>>;

// 每个阶段展开一次硬边。Parent 记录首条确定路径，同一段的所有字段保留原 Ordinal。
struct LoadPlan
{
    std::shared_ptr<LoadRequest> Request;
    std::map<ProductId, ProductId> Parent;
    std::vector<ProductId> Order;
    std::vector<LoadLocation> Prefix;
    [[nodiscard]] bool Contains(ProductId id) const { return Order.back() == id || Parent.contains(id); }
    [[nodiscard]] Status Build(const RecordTable& source);
    [[nodiscard]] LoadReport Describe(const RecordTable& source, LoadReport report) const;
};

class LoadGraph final
{
public:
    LoadGraph(RecordTable& records, std::unique_ptr<IoDispatcher> io);
    [[nodiscard]] static Status Validate(const AssetSource& source);
    ~LoadGraph();
    LoadGraph(const LoadGraph&) = delete;
    LoadGraph& operator=(const LoadGraph&) = delete;
    LoadGraph(LoadGraph&&) = delete;
    LoadGraph& operator=(LoadGraph&&) = delete;
    [[nodiscard]] Status Advance(std::span<const std::shared_ptr<LoadRequest>> requests);
    [[nodiscard]] Status TakeOver(const std::shared_ptr<LoadRequest>& request);
    [[nodiscard]] bool EnqueueLocked(const std::shared_ptr<LoadRequest>& request, const LoadReport* retry);

private:
    friend class LoadAttempt;
    friend class RequestTable;
    friend class UpdateGroup;
    void DrainSynchronously();
    void InvalidateLocked(const std::set<ProductId>& ids);
    [[nodiscard]] bool MatchesFailureLocked(const LoadReport& failure) const;
    void AdmitPendingLocked();
    void ResumeRootsLocked();
    void Admit(const std::shared_ptr<LoadRequest>& request);
    void Progress(ProductId id, Waiters waiting);
    void Fail(const Waiters& waiting, const LoadReport& report);
    void FinishFailureLocked(LoadRequest& request, LoadReport report);
    void Prune();
    [[nodiscard]] Status DriveTarget();
    [[nodiscard]] Status WaitForInput(LoadAttempt& attempt);
    void RestorePriority(LoadAttempt& attempt);
    const LoadPlan* SyncPlan{};
    RecordTable& Records;
    std::unique_ptr<IoDispatcher> Io;
    std::map<std::uint64_t, LoadPlan> Plans;
    std::map<ProductId, std::unique_ptr<LoadAttempt>> Active;
    std::vector<std::unique_ptr<LoadAttempt>> Retiring;
    // Worker 仅在 RecordGate 下登记提交、校验故障，实际接纳和消费故障由宿主执行。
    Waiters Pending;
    struct CachedFailure
    {
        LoadReport Original;
        // 同一物理失败可被多个入口观察。每个入口只保留最后一条实际请求，不累积重复通知。
        std::map<ProductId, LoadReport> Paths;
    };
    std::map<ProductId, CachedFailure> Failed;
    std::uint64_t Sequence{};
};
} // namespace pg::asset::detail
