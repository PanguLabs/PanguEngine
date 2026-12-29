#pragma once

#include <TaskScheduler.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <thread>
#include <vector>

namespace pg::asset::detail
{
struct BlockRead;

// Dispatcher 先占用操作槽再排队，每槽最多一个待取项。队列不承载任意闭包。
class IoQueue final
{
public:
    explicit IoQueue(std::size_t readers);
    ~IoQueue();
    IoQueue(const IoQueue&) = delete;
    IoQueue& operator=(const IoQueue&) = delete;
    IoQueue(IoQueue&&) = delete;
    IoQueue& operator=(IoQueue&&) = delete;

    void Push(BlockRead& read, task::Priority priority);
    void Reprioritize(BlockRead& read, task::Priority priority);
    void Cancel(BlockRead& read);
    [[nodiscard]] bool WaitForRead(const BlockRead& read, std::chrono::steady_clock::time_point deadline);
    [[nodiscard]] std::uint64_t ReaderStarts() const noexcept { return Starts.load(); }
    void Stop();
    void Join();

private:
    struct PendingRead
    {
        BlockRead* Read;
        task::Priority Priority;
    };
    void Run();
    [[nodiscard]] BlockRead* Take();

    std::mutex Mutex;
    std::condition_variable Changed;
    std::condition_variable Completed;
    std::uint64_t ProgressSequence{};
    std::atomic<std::uint64_t> Starts;
    std::list<PendingRead> Pending;
    std::size_t PriorityPops{};
    bool Stopping{};
    std::vector<std::thread> Readers;
};
} // namespace pg::asset::detail
