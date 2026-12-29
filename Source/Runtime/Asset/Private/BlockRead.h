#pragma once

#include "AssetSourceAccess.h"
#include "BudgetLedger.h"
#include "IoDispatcher.h"
#include <utility>

#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <Error.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <atomic>
#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#ifdef PG_ASSET_TEST_DIGEST_GATE
#include <mutex>
#include <semaphore>
#endif

namespace pg::asset::detail
{
struct ByteReservation
{
    std::shared_ptr<std::atomic<std::uint64_t>> Used;
    std::uint64_t Size;
    ByteReservation(std::shared_ptr<std::atomic<std::uint64_t>> used, std::uint64_t size);
    ~ByteReservation();
    ByteReservation(const ByteReservation&) = delete;
    ByteReservation& operator=(const ByteReservation&) = delete;
    ByteReservation(ByteReservation&&) = delete;
    ByteReservation& operator=(ByteReservation&&) = delete;
};

struct BlockStorage
{
    BlockStorage(const std::shared_ptr<std::atomic<std::uint64_t>>& used, std::uint64_t size, Reservation budget)
        : Budget(std::move(budget))
        , Local(used, size)
    {
    }
    Reservation Budget;
    // 保留独立 Dispatcher 的局部限流，不再向管理器申请第二份字节。
    ByteReservation Local;
    Bytes Content;
};

struct ReadKey
{
    BatchId Batch;
    ChunkId Chunk;
    auto operator<=>(const ReadKey&) const = default;
};

struct Subscription
{
    task::Priority Priority;
    BlockCompletion Completion;
};

enum class DriveMode : std::uint8_t
{
    kPump,
    kAdvance,
    kWait,
};

#ifdef PG_ASSET_TEST_DIGEST_GATE
struct DigestGate
{
    std::binary_semaphore Verified{0};
    std::mutex Release;
};
#endif

// 每个尝试有独立对象。Dispatcher 保留所有权直到物理读取和校验均进入终态。
struct BlockRead
{
    BlockRead(AssetSource source, ReadKey key, ChunkInfo info, const std::shared_ptr<std::atomic<std::uint64_t>>& used,
              Reservation budget);

    void Read();
    [[nodiscard]] bool Finished() const noexcept;
    [[nodiscard]] Status Verify(std::atomic<std::uint64_t>& checks) const noexcept;
    [[nodiscard]] Result<task::Progress> Advance(task::TaskScheduler& scheduler, DriveMode mode,
                                                 std::atomic<std::uint64_t>& checks);
    [[nodiscard]] Result<BlockLease> Outcome() const;
    [[nodiscard]] task::Priority Highest() const;

    AssetSource Source;
    ReadKey Key;
    ChunkInfo Info;
    std::shared_ptr<BlockStorage> Storage;

    // IO 线程通过 ReadDone 发布 Failure 和 Content。此后仅宿主修改 Failure。
    std::atomic<bool> ReadDone;
    std::optional<Error> Failure;
    std::optional<task::TaskHandle> Digest;
#ifdef PG_ASSET_TEST_DIGEST_GATE
    DigestGate* Gate{};
#endif
    bool VerifiedInline{};
    std::map<std::uint64_t, Subscription> Waiters;
};
} // namespace pg::asset::detail
