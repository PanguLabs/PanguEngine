#pragma once
#include "BudgetLedger.h"
#include "IoDispatcher.h"
#include "LoadGraph.h"
#include "LoaderRegistry.h"
#include <AssetHandle.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <cstdint>
#include <memory>
#include <optional>

namespace pg::asset::detail
{
class RecordTable;
// 宿主独占。Worker 只访问固定来源、Loader、预算与解码槽，终态后才允许宿主读取槽和析构。
class LoadAttempt final
{
public:
    LoadAttempt(LoadGraph& graph, ProductId id, std::uint64_t sequence);
    ~LoadAttempt() = default;
    LoadAttempt(const LoadAttempt&) = delete;
    LoadAttempt& operator=(const LoadAttempt&) = delete;
    LoadAttempt(LoadAttempt&&) = delete;
    LoadAttempt& operator=(LoadAttempt&&) = delete;
    [[nodiscard]] Status Start();
    [[nodiscard]] Status Advance();
    void ProtectDelivery() const;
    void SetPriority(task::Priority priority);
    void Cancel();
    [[nodiscard]] bool Reap(bool drain);
    [[nodiscard]] bool ValidLocked(const Record& record);
    void PublishLocked(Record& record);
    [[nodiscard]] bool NeededLocked();

private:
    friend class RecordTable;
    friend class LoadGraph;
    friend class RequestTable;
    Waiters Demand;
    std::uint64_t Observed{};
    LoadReport Report;
    RecordKey Token;

    LoadGraph& Graph;
    RecordTable& Records;
    IoDispatcher& Io;
    AssetSource Source;
    const ProductInfo& Product;
    task::TaskScheduler& Scheduler;
    task::Priority Priority{task::Priority::kNormal};
    std::shared_ptr<LoaderLease> Loader;
    std::uint64_t ColdBytes{};
    Reservation Budget;
    std::optional<ReadTicket> Read;
    std::optional<Result<BlockLease>> Block;
    std::optional<task::TaskHandle> Task;
    std::optional<Result<DecodedPayload>> Decoded;
};
} // namespace pg::asset::detail
