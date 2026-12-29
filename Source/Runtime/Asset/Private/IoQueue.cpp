#include "IoQueue.h"

#include "BlockRead.h"

#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <mutex>

namespace pg::asset::detail
{
IoQueue::IoQueue(std::size_t readers)
{
    Readers.reserve(readers);
    for (std::size_t index = 0; index < readers; ++index)
    {
        Readers.emplace_back([this] { Run(); });
    }
}

IoQueue::~IoQueue()
{
    Stop();
    Join();
}

void IoQueue::Push(BlockRead& read, task::Priority priority)
{
    const std::scoped_lock lock(Mutex);
    Pending.push_back({.Read = &read, .Priority = priority});
    Changed.notify_one();
}

void IoQueue::Reprioritize(BlockRead& read, task::Priority priority)
{
    const std::scoped_lock lock(Mutex);
    const auto it = std::ranges::find(Pending, &read, &PendingRead::Read);
    if (it != Pending.end())
    {
        it->Priority = priority;
    }
}

void IoQueue::Cancel(BlockRead& read)
{
    const std::scoped_lock lock(Mutex);
    const auto it = std::ranges::find(Pending, &read, &PendingRead::Read);
    if (it != Pending.end())
    {
        Pending.erase(it);
        read.ReadDone.store(true);
    }
    // 已领取的同步后端不可中断，原尝试收到回报后不再启动校验。
}

bool IoQueue::WaitForRead(const BlockRead& read, std::chrono::steady_clock::time_point deadline)
{
    std::unique_lock lock(Mutex);
    while (!read.ReadDone.load())
    {
        const auto sequence = ProgressSequence;
        if (!Completed.wait_until(lock, deadline, [&] { return sequence != ProgressSequence; }))
        {
            return false;
        }
    }
    return true;
}

void IoQueue::Stop()
{
    const std::scoped_lock lock(Mutex);
    Stopping = true;
    Changed.notify_all();
}

void IoQueue::Join()
{
    for (auto& reader : Readers)
    {
        reader.join();
    }
    Readers.clear();
}

BlockRead* IoQueue::Take()
{
    std::unique_lock lock(Mutex);
    Changed.wait(lock, [this] { return Stopping || !Pending.empty(); });
    if (Pending.empty())
    {
        return nullptr;
    }
    // 与 Task 就绪队列一致，每八次按优先级取出后服务一次最早的请求。
    constexpr std::size_t kPriorityBurst = 8;
    auto it = Pending.begin();
    if (PriorityPops == kPriorityBurst)
    {
        PriorityPops = 0;
    }
    else
    {
        ++PriorityPops;
        it = std::ranges::min_element(Pending, {}, &PendingRead::Priority);
    }
    auto* read = it->Read;
    Pending.erase(it);
    return read;
}

void IoQueue::Run()
{
    while (auto* read = Take())
    {
        // 两个计数均不超过宿主已接纳的票号，每次物理尝试至多开始和完成一次。
        ++Starts;
        read->Read();
        const std::scoped_lock lock(Mutex);
        // 最后一次访问。发布后宿主可立即回收原操作，禁止再解引用 read。
        read->ReadDone.store(true);
        ++ProgressSequence;
        Completed.notify_one();
    }
}
} // namespace pg::asset::detail
