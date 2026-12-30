#pragma once

#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <TaskFunction.h>
#include <TaskScheduler.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace pg::asset
{
namespace detail
{
struct BlockReadTestAccess;
struct Charge;
} // namespace detail

using BlockCompletion = task::detail::TaskFunction<void(Result<BlockLease>) noexcept>;

class ReadTicket final
{
public:
    ReadTicket() = default;
    [[nodiscard]] bool Expired() const noexcept { return Attempt.expired(); }

private:
    friend class IoDispatcher;
    friend struct detail::BlockReadTestAccess;
    std::weak_ptr<detail::BlockRead> Attempt;
    std::uint64_t Waiter{};
};

struct IoDesc
{
    std::size_t Operations{};
    std::size_t Waiters{};
    std::uint64_t ByteLimit{};
    std::size_t Readers{1};
};

struct IoCounts
{
    std::uint64_t ReaderStarts{};
    std::uint64_t HashStarts{};
    std::size_t Waiters{};
    std::size_t InFlight{};
    std::size_t PendingDelivery{};
};

// 所有操作均在 Task 宿主线程串行。调度器须活得更久。
// 回调可取消其他订阅、提交新请求，不得重入推进、关闭或析构。
class PG_ASSET_API IoDispatcher final
{
public:
    [[nodiscard]] static Result<std::unique_ptr<IoDispatcher>> Create(task::TaskScheduler& scheduler, IoDesc desc);
    ~IoDispatcher();
    IoDispatcher(const IoDispatcher&) = delete;
    IoDispatcher& operator=(const IoDispatcher&) = delete;
    IoDispatcher(IoDispatcher&&) = delete;
    IoDispatcher& operator=(IoDispatcher&&) = delete;

    // 管理器传入预算凭证。新读取须预留整块，同账本合并已有读取可传零块预留。
    // 仅在调用内借用，接纳后由底层存储独立持有块额度。
    [[nodiscard]] Result<ReadTicket> Request(const AssetSource& source, ChunkId id, task::Priority priority,
                                             BlockCompletion completion, detail::Charge* reservation = nullptr);
    [[nodiscard]] Status Reprioritize(const ReadTicket& ticket, task::Priority priority);
    [[nodiscard]] Status Cancel(const ReadTicket& ticket);
    // 仅交付目标订阅。回调接收业务错误，票据在领取时失效。
    [[nodiscard]] Result<task::Progress> Advance(const ReadTicket& ticket);
    // 同步领取代替该票据的完成回调。超时或推进被拒时票据继续有效。
    [[nodiscard]] Result<BlockLease> Wait(ReadTicket ticket, std::chrono::steady_clock::time_point deadline);
    // 异步更新不抢占 Worker 工作。limit 限制交付数。
    [[nodiscard]] Result<std::size_t> PumpCompletions(std::size_t limit);
    [[nodiscard]] Status BeginClose();
    [[nodiscard]] Status TryClose();

    [[nodiscard]] Result<task::Priority> EffectivePriority(const ReadTicket& ticket) const;
    [[nodiscard]] IoCounts Inspect() const noexcept;
    [[nodiscard]] bool HasReadSlots(std::size_t required) const noexcept;
    [[nodiscard]] std::uint64_t ReservedBytes() const noexcept;
    [[nodiscard]] std::uint64_t LogicalChecks() const noexcept;

private:
    IoDispatcher(task::TaskScheduler& scheduler, IoDesc desc);
    struct Impl;
    std::unique_ptr<Impl> Data;
};
} // namespace pg::asset
