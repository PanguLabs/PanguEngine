#include "BlockRead.h"

#include "AssetSourceAccess.h"
#include "BudgetLedger.h"
#include "IoDispatcher.h"
#include <AssetBudget.h>
#include <chrono>

#include <AssetError.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <ContentSha256.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <stop_token>
#include <utility>
#ifdef PG_ASSET_TEST_DIGEST_GATE
#include <mutex>
#endif

namespace pg::asset
{
ByteView BlockLease::View() const noexcept { return Data ? ByteView{Data->Content} : ByteView{}; }

namespace detail
{
ByteReservation::ByteReservation(std::shared_ptr<std::atomic<std::uint64_t>> used, std::uint64_t size)
    : Used(std::move(used))
    , Size(size)
{
    Used->fetch_add(Size);
}
ByteReservation::~ByteReservation() { Used->fetch_sub(Size); }

BlockRead::BlockRead(AssetSource source, ReadKey key, ChunkInfo info,
                     const std::shared_ptr<std::atomic<std::uint64_t>>& used, Reservation budget)
    : Source(std::move(source))
    , Key(key)
    , Info(info)
    , Storage(std::make_shared<BlockStorage>(used, info.Size, std::move(budget)))
{
}

void BlockRead::Read()
{
    const auto start = std::chrono::steady_clock::now();
    auto result = AssetSourceAccess::ReadStored(Source, Key.Chunk, Info.Size);
    if (Storage->Budget)
    {
        Storage->Budget->AddTime(&AssetStats::ReadTime, std::chrono::steady_clock::now() - start);
    }
    if (!result)
    {
        Failure = result.error();
    }
    else if (result->size() != Info.Size)
    {
        Failure = MakeAssetError(AssetError::kReadFailed);
    }
    else
    {
        Storage->Content = std::move(*result);
    }
}

bool BlockRead::Finished() const noexcept
{
    if (!ReadDone.load())
    {
        return false;
    }
    if (!Digest)
    {
        return true;
    }
    const auto state = Digest->Inspect();
    return state != task::TaskState::kRunning && state != task::TaskState::kQueued;
}

task::Priority BlockRead::Highest() const
{
    auto priority = task::Priority::kBackground;
    for (const auto& entry : Waiters)
    {
        priority = std::min(priority, entry.second.Priority);
    }
    return priority;
}

Status BlockRead::Verify(std::atomic<std::uint64_t>& checks) const noexcept
{
    // 每次尝试至多执行一次，计数由接纳时的单调票号上界保护。
    ++checks;
    const auto start = std::chrono::steady_clock::now();
    const auto digest = ContentSha256(Storage->Content);
    if (Storage->Budget)
    {
        Storage->Budget->AddTime(&AssetStats::VerifyTime, std::chrono::steady_clock::now() - start);
    }
    if (digest != Info.Sha256)
    {
        return std::unexpected(MakeAssetError(AssetError::kReadFailed));
    }
    return {};
}

Result<task::Progress> BlockRead::Advance(task::TaskScheduler& scheduler, DriveMode mode,
                                          std::atomic<std::uint64_t>& checks)
{
    if (!ReadDone.load())
    {
        return task::Progress::kWaiting;
    }
    if (Failure || VerifiedInline)
    {
        return task::Progress::kCompleted;
    }
    if (!Digest)
    {
        auto submitted = scheduler.Submit({
            .Work = [this, &checks](const std::stop_token& stop) noexcept -> Status
            {
                if (stop.stop_requested())
                {
                    return std::unexpected(task::MakeTaskError(task::TaskError::kCancelled));
                }
                auto result = Verify(checks);
#ifdef PG_ASSET_TEST_DIGEST_GATE
                if (result && Gate)
                {
                    Gate->Verified.release();
                    const std::scoped_lock hold(Gate->Release);
                }
#endif
                return result;
            },
            .Priority = Highest(),
        });
        if (!submitted)
        {
            // 受管读取保留已读块。宿主下一轮会先定向回收终态，无需为临时满队列重读。
            if (mode == DriveMode::kPump && Storage->Budget &&
                submitted.error() == task::MakeTaskError(task::TaskError::kCapacityExhausted))
            {
                return task::Progress::kWaiting;
            }
            if (mode == DriveMode::kWait &&
                submitted.error() == task::MakeTaskError(task::TaskError::kCapacityExhausted))
            {
                // 唯一宿主同步等待已占用一个 IO 槽。只对这块执行纯摘要，不扩充 Task 或领取其他完成项。
                if (auto checked = Verify(checks); !checked)
                {
                    Failure = checked.error();
                }
                VerifiedInline = true;
                return task::Progress::kCompleted;
            }
            Failure = submitted.error();
            return task::Progress::kCompleted;
        }
        Digest.emplace(std::move(*submitted));
        return task::Progress::kAdvanced;
    }
    if (mode == DriveMode::kAdvance && !Finished())
    {
        const auto progress = scheduler.Advance(Digest->Ticket());
        if (!progress && !Finished())
        {
            // 调度器拒绝本次推进时保留订阅，宿主退出回调后可以重试。
            return std::unexpected(progress.error());
        }
    }
    // 宿主可能已领取 Task 完成项。持有的 Handle 仍可观察终态，不能再依赖票据。
    switch (Digest->Inspect())
    {
    case task::TaskState::kQueued:
    case task::TaskState::kRunning:
        return task::Progress::kWaiting;
    case task::TaskState::kCancelled:
        Failure = task::MakeTaskError(task::TaskError::kCancelled);
        break;
    case task::TaskState::kFailed:
        Failure = MakeAssetError(AssetError::kReadFailed);
        break;
    case task::TaskState::kSucceeded:
        break;
    }
    return task::Progress::kCompleted;
}

Result<BlockLease> BlockRead::Outcome() const
{
    if (Failure)
    {
        return std::unexpected(*Failure);
    }
    return BlockLease{Storage};
}
} // namespace detail
} // namespace pg::asset
