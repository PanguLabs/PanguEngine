#include "IoDispatcher.h"

#include "AssetSourceAccess.h"
#include "BlockRead.h"
#include "BudgetLedger.h"
#include "IoQueue.h"

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <Check.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset
{
using detail::BlockRead;
using detail::DriveMode;
using task::MakeTaskError;
using task::TaskError;

struct IoDispatcher::Impl
{
    Impl(task::TaskScheduler& scheduler, IoDesc desc)
        : Scheduler(&scheduler)
        , Limits(desc)
        , Queue(desc.Readers)
    {
    }

    [[nodiscard]] Status CheckHost() const
    {
        if (std::this_thread::get_id() != Host)
        {
            return std::unexpected(MakeTaskError(TaskError::kWrongThread));
        }
        return {};
    }

    [[nodiscard]] Result<std::shared_ptr<BlockRead>> Resolve(const ReadTicket& ticket) const
    {
        if (auto status = CheckHost(); !status)
        {
            return std::unexpected(status.error());
        }
        auto read = ticket.Attempt.lock();
        if (read)
        {
            const auto it = Active.find(read->Key);
            const bool owned =
                (it != Active.end() && it->second == read) || std::ranges::find(Ready, read) != Ready.end();
            if (owned && read->Waiters.contains(ticket.Waiter))
            {
                return read;
            }
        }
        return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
    }

    void Collect()
    {
        std::erase_if(Retiring, [this](const auto& read) { return read->Finished() && ReleaseDigest(*read); });
    }

    [[nodiscard]] bool ReleaseDigest(const BlockRead& read) const
    {
        if (!read.Digest)
        {
            return true;
        }
        // 宿主也能先经 Task 的全局交付队列领取，此时票据已经失效。
        const auto released = Scheduler->ReleaseCompletion(read.Digest->Ticket());
        return released || released.error() == MakeTaskError(TaskError::kInvalidHandle);
    }

    void Update(BlockRead& read)
    {
        const auto priority = read.Highest();
        if (!read.ReadDone.load())
        {
            Queue.Reprioritize(read, priority);
        }
        if (read.Digest && !read.Finished())
        {
            // 仅宿主能回收 Task 票据，未终结的任务仍有有效票据。
            PG_CHECK(Scheduler->SetPriority(read.Digest->Ticket(), priority), "Invalid block digest priority");
        }
    }

    // 交付队列只保存仍有等待者的终态，长度受 Waiters 限制。释放操作槽后同键即可重试。
    void Publish(const std::shared_ptr<BlockRead>& read)
    {
        const auto it = Active.find(read->Key);
        if (it == Active.end() || it->second != read)
        {
            return;
        }
        if (read->Failure)
        {
            read->Storage.reset();
        }
        PG_CHECK(ReleaseDigest(*read), "Cannot release completed block digest");
        Ready.push_back(read);
        Active.erase(it);
    }

    void Retire(const std::shared_ptr<BlockRead>& read)
    {
        const auto it = Active.find(read->Key);
        if (it == Active.end() || it->second != read)
        {
            Ready.erase(std::ranges::find(Ready, read));
            return;
        }
        Active.erase(it);
        if (!read->ReadDone.load())
        {
            Queue.Cancel(*read);
        }
        if (read->Digest)
        {
            PG_CHECK(read->Digest->Cancel(), "Failed to stop block digest");
        }
        if (!read->Finished() || !ReleaseDigest(*read))
        {
            Retiring.push_back(read);
        }
    }

    void Deliver(const std::shared_ptr<BlockRead>& read, std::uint64_t waiter, bool notify = true)
    {
        const auto claimed = read->Waiters.extract(waiter);
        --Waiters;
        if (read->Waiters.empty())
        {
            Ready.erase(std::ranges::find(Ready, read));
        }
        if (notify)
        {
            claimed.mapped().Completion(read->Outcome());
        }
    }

    [[nodiscard]] Result<BlockLease> WaitForBlock(const std::shared_ptr<BlockRead>& read, std::uint64_t waiter,
                                                  std::chrono::steady_clock::time_point deadline)
    {
        for (;;)
        {
            if (std::chrono::steady_clock::now() >= deadline &&
                !(read->Finished() && (read->Failure || read->Digest || read->VerifiedInline)))
            {
                return std::unexpected(MakeTaskError(TaskError::kTimedOut));
            }
            const auto progress = read->Advance(*Scheduler, DriveMode::kWait, Checks);
            if (!progress)
            {
                return std::unexpected(progress.error());
            }
            if (*progress == task::Progress::kCompleted)
            {
                Publish(read);
                Deliver(read, waiter, false);
                return read->Outcome();
            }
            if (read->Digest)
            {
                if (auto outcome = Scheduler->Wait(read->Digest->Ticket(), deadline); !outcome)
                {
                    return std::unexpected(outcome.error());
                }
            }
            else if (!Queue.WaitForRead(*read, deadline))
            {
                return std::unexpected(MakeTaskError(TaskError::kTimedOut));
            }
        }
    }

    const std::thread::id Host = std::this_thread::get_id();
    task::TaskScheduler* Scheduler;
    IoDesc Limits;
    std::shared_ptr<std::atomic<std::uint64_t>> Used = std::make_shared<std::atomic<std::uint64_t>>();
    std::atomic<std::uint64_t> Checks;
    std::uint64_t Sequence{};
    std::size_t Waiters{};
    bool Driving{};
    bool Closing{};
    std::map<detail::ReadKey, std::shared_ptr<BlockRead>> Active;
    std::list<std::shared_ptr<BlockRead>> Ready;
    std::vector<std::shared_ptr<BlockRead>> Retiring;
    detail::IoQueue Queue;
};

IoDispatcher::IoDispatcher(task::TaskScheduler& scheduler, IoDesc desc)
    : Data(std::make_unique<Impl>(scheduler, desc))
{
}

Result<std::unique_ptr<IoDispatcher>> IoDispatcher::Create(task::TaskScheduler& scheduler, IoDesc desc)
{
    constexpr std::size_t kMaximumReaders = 256;
    if (desc.Operations == 0 || desc.Waiters == 0 || desc.Readers == 0 || desc.Readers > kMaximumReaders ||
        desc.Readers > desc.Operations)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidDescription));
    }
    if (auto status = scheduler.CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    return std::unique_ptr<IoDispatcher>(new IoDispatcher(scheduler, desc));
}

IoDispatcher::~IoDispatcher()
{
    PG_CHECK(BeginClose(), "IoDispatcher must close on the host outside completion callbacks");
    Data->Queue.Join();
    for (const auto& read : Data->Retiring)
    {
        if (read->Digest && !read->Finished())
        {
            PG_CHECK(Data->Scheduler->Wait(read->Digest->Ticket(), std::chrono::steady_clock::time_point::max()),
                     "Cannot drain block digest");
        }
    }
    Data->Collect();
    PG_CHECK(Data->Retiring.empty(), "Cannot release retired block digests");
}

Result<ReadTicket> IoDispatcher::Request(const AssetSource& source, ChunkId id, task::Priority priority,
                                         BlockCompletion completion, detail::Charge* reservation)
{
    if (auto status = Data->CheckHost(); !status)
    {
        return std::unexpected(status.error());
    }
    if (Data->Closing)
    {
        return std::unexpected(MakeTaskError(TaskError::kClosed));
    }
    if (!completion || priority > task::Priority::kBackground)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidDescription));
    }
    if (Data->Waiters == Data->Limits.Waiters || Data->Sequence == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    // Batch 唯一指向接纳时冻结的根、路径、长度和摘要。每个 Dispatcher 自有合并表。
    const detail::ReadKey key{.Batch = detail::AssetSourceAccess::Batch(source), .Chunk = id};
    auto found = Data->Active.find(key);
    if (found != Data->Active.end())
    {
        // 后端可能已经失败，或者摘要已完成但宿主尚未领取，均不能再合并新请求。
        const auto& existing = found->second;
        if (existing->ReadDone.load() && (existing->Failure || (existing->Digest && existing->Finished())))
        {
            if (auto status = Data->Scheduler->CheckHostProgress(); !status)
            {
                return std::unexpected(status.error());
            }
            PG_CHECK(existing->Advance(*Data->Scheduler, DriveMode::kPump, Data->Checks) == task::Progress::kCompleted,
                     "Invalid terminal read");
            Data->Publish(existing);
            found = Data->Active.end();
        }
    }
    std::shared_ptr<BlockRead> read;
    if (found != Data->Active.end())
    {
        read = found->second;
        if (reservation != nullptr)
        {
            const auto* shared = read->Storage->Budget.get();
            if (shared == nullptr)
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
            }
            if (auto merged = reservation->TakeBlock(read->Info.Size, shared); !merged)
            {
                return std::unexpected(merged.error());
            }
        }
    }
    else
    {
        Data->Collect();
        if (Data->Active.size() + Data->Retiring.size() >= Data->Limits.Operations)
        {
            return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
        }
        const auto* info = source.FindChunk(id);
        if (info == nullptr)
        {
            return std::unexpected(MakeAssetError(AssetError::kUnknownChunk));
        }
        constexpr auto kMaximumDigestBytes = std::numeric_limits<std::uint64_t>::max() / 8;
        // 只有宿主增加预留，其他线程只会归还。先做减法避免溢出。
        if (info->Size > Bytes{}.max_size() || info->Size > kMaximumDigestBytes ||
            info->Size > Data->Limits.ByteLimit - Data->Used->load())
        {
            return std::unexpected(MakeAssetError(AssetError::kLimitExceeded));
        }
        detail::Reservation block;
        if (reservation != nullptr)
        {
            auto split = reservation->TakeBlock(info->Size, nullptr);
            if (!split)
            {
                return std::unexpected(split.error());
            }
            block = std::move(*split);
        }
        read = std::make_shared<BlockRead>(source, key, *info, Data->Used, std::move(block));
        Data->Active.emplace(key, read);
    }

    ReadTicket ticket;
    ticket.Attempt = read;
    ticket.Waiter = ++Data->Sequence;
    read->Waiters.emplace(ticket.Waiter,
                          detail::Subscription{.Priority = priority, .Completion = std::move(completion)});
    ++Data->Waiters;
    if (found == Data->Active.end())
    {
        Data->Queue.Push(*read, priority);
    }
    else
    {
        Data->Update(*read);
    }
    return ticket;
}

Status IoDispatcher::Reprioritize(const ReadTicket& ticket, task::Priority priority)
{
    auto read = Data->Resolve(ticket);
    if (!read)
    {
        return std::unexpected(read.error());
    }
    if (priority > task::Priority::kBackground)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidDescription));
    }
    (*read)->Waiters.at(ticket.Waiter).Priority = priority;
    Data->Update(**read);
    return {};
}

Status IoDispatcher::Cancel(const ReadTicket& ticket)
{
    auto read = Data->Resolve(ticket);
    if (!read)
    {
        return std::unexpected(read.error());
    }
    const auto removed = (*read)->Waiters.extract(ticket.Waiter);
    --Data->Waiters;
    if ((*read)->Waiters.empty())
    {
        Data->Retire(*read);
    }
    else
    {
        Data->Update(**read);
    }
    return {};
}

Result<task::Progress> IoDispatcher::Advance(const ReadTicket& ticket)
{
    auto read = Data->Resolve(ticket);
    if (!read)
    {
        return std::unexpected(read.error());
    }
    if (Data->Driving)
    {
        return std::unexpected(MakeTaskError(TaskError::kReentrant));
    }
    if (auto status = Data->Scheduler->CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    Data->Driving = true;
    Data->Collect();
    const auto progress = (*read)->Advance(*Data->Scheduler, DriveMode::kAdvance, Data->Checks);
    if (progress == task::Progress::kCompleted)
    {
        Data->Publish(*read);
        Data->Deliver(*read, ticket.Waiter);
    }
    Data->Driving = false;
    return progress;
}

// 同步等待按值固定票据，避免跨阻塞区间借用调用方的票据存储。
// NOLINTNEXTLINE(performance-unnecessary-value-param)
Result<BlockLease> IoDispatcher::Wait(ReadTicket ticket, std::chrono::steady_clock::time_point deadline)
{
    auto read = Data->Resolve(ticket);
    if (!read)
    {
        return std::unexpected(read.error());
    }
    if (Data->Driving)
    {
        return std::unexpected(MakeTaskError(TaskError::kReentrant));
    }
    if (auto status = Data->Scheduler->CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    Data->Driving = true;
    const auto result = Data->WaitForBlock(*read, ticket.Waiter, deadline);
    Data->Driving = false;
    return result;
}

Result<std::size_t> IoDispatcher::PumpCompletions(std::size_t limit)
{
    if (auto status = Data->CheckHost(); !status)
    {
        return std::unexpected(status.error());
    }
    if (Data->Driving)
    {
        return std::unexpected(MakeTaskError(TaskError::kReentrant));
    }
    if (auto status = Data->Scheduler->CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    Data->Driving = true;
    Data->Collect();
    // 先采样再交付，新完成排在上一轮未领取项之后。回调可能撤销后续订阅。
    for (auto it = Data->Active.begin(); it != Data->Active.end();)
    {
        const auto& read = (it++)->second;
        if (read->Advance(*Data->Scheduler, DriveMode::kPump, Data->Checks) == task::Progress::kCompleted)
        {
            Data->Publish(read);
        }
    }
    std::size_t delivered{};
    while (delivered < limit && !Data->Ready.empty())
    {
        const auto read = Data->Ready.front();
        Data->Deliver(read, read->Waiters.begin()->first);
        ++delivered;
    }
    Data->Driving = false;
    return delivered;
}

Status IoDispatcher::BeginClose()
{
    if (auto status = Data->CheckHost(); !status)
    {
        return status;
    }
    if (Data->Driving)
    {
        return std::unexpected(MakeTaskError(TaskError::kReentrant));
    }
    Data->Driving = true;
    Data->Closing = true;
    while (!Data->Active.empty())
    {
        const auto read = Data->Active.begin()->second;
        Data->Waiters -= read->Waiters.size();
        Data->Retire(read);
        read->Waiters.clear();
    }
    while (!Data->Ready.empty())
    {
        const auto read = Data->Ready.front();
        Data->Ready.pop_front();
        Data->Waiters -= read->Waiters.size();
        read->Waiters.clear();
    }
    Data->Queue.Stop();
    Data->Driving = false;
    return {};
}

Status IoDispatcher::TryClose()
{
    if (auto status = BeginClose(); !status)
    {
        return status;
    }
    Data->Collect();
    if (!Data->Retiring.empty())
    {
        return std::unexpected(MakeTaskError(TaskError::kBusy));
    }
    Data->Queue.Join();
    return {};
}

Result<task::Priority> IoDispatcher::EffectivePriority(const ReadTicket& ticket) const
{
    auto read = Data->Resolve(ticket);
    if (!read)
    {
        return std::unexpected(read.error());
    }
    return (*read)->Highest();
}
std::uint64_t IoDispatcher::ReservedBytes() const noexcept { return Data->Used->load(); }
std::uint64_t IoDispatcher::LogicalChecks() const noexcept { return Data->Checks.load(); }

bool IoDispatcher::HasReadSlots(std::size_t required) const noexcept
{
    PG_CHECK(Data->CheckHost(), "IoDispatcher inspection requires the host");
    const auto occupied = Data->Active.size() + Data->Retiring.size();
    return !Data->Closing && required <= Data->Limits.Waiters - Data->Waiters &&
           required <= Data->Limits.Operations - occupied &&
           required <= std::numeric_limits<std::uint64_t>::max() - Data->Sequence;
}

IoCounts IoDispatcher::Inspect() const noexcept
{
    PG_CHECK(Data->CheckHost(), "IoDispatcher inspection requires the host");
    IoCounts counts{
        .ReaderStarts = Data->Queue.ReaderStarts(),
        .HashStarts = LogicalChecks(),
        .Waiters = Data->Waiters,
        .InFlight = Data->Active.size() + Data->Retiring.size(),
    };
    for (const auto& read : Data->Ready)
    {
        counts.PendingDelivery += read->Waiters.size();
    }
    return counts;
}
} // namespace pg::asset
