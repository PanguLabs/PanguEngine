#include <Result.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <benchmark/registration.h>
#include <benchmark/state.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ratio>
#include <stop_token>
#include <taskflow/core/async.hpp> // IWYU pragma: keep
#include <taskflow/core/async_task.hpp>
#include <taskflow/core/executor.hpp>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <errhandlingapi.h>
#include <heapapi.h>
#include <minwinbase.h>
#include <winerror.h>
#elifdef __APPLE__
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

namespace pg::task
{
namespace
{
using Clock = std::chrono::steady_clock;
using Nanoseconds = std::chrono::duration<double, std::nano>;
constexpr std::size_t kTasks = 10000;

enum class Backend : std::uint8_t
{
    kSerial,
    kTaskflow,
    kScheduler,
};

enum class Shape : std::uint8_t
{
    kEmpty,
    kChain,
    kFanIn,
};

// 仅预热批采样。跨动态库用进程堆统计，避免替换分配器改变测量路径。
[[nodiscard]] std::size_t AllocatedBytes() noexcept
{
#ifdef _WIN32
    auto* const heap = GetProcessHeap();
    if (HeapLock(heap) == 0)
    {
        return 0;
    }
    PROCESS_HEAP_ENTRY entry{};
    std::size_t bytes{};
    while (HeapWalk(heap, &entry) != 0)
    {
        if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0)
        {
            bytes += entry.cbData;
        }
    }
    const bool complete = GetLastError() == ERROR_NO_MORE_ITEMS;
    return HeapUnlock(heap) != 0 && complete ? bytes : 0;
#elifdef __APPLE__
    malloc_statistics_t stats{};
    malloc_zone_statistics(nullptr, &stats);
    return stats.size_in_use;
#else
    const auto stats = mallinfo2();
    return stats.uordblks + stats.hblkhd;
#endif
}

struct Sample
{
    std::vector<double> Queue = std::vector<double>(kTasks, -1.0);
    std::size_t Submitted{};
    std::size_t Terminal{};
    std::size_t Peak{};
    Nanoseconds Elapsed{};
    Nanoseconds Exit{};

    [[nodiscard]] auto Body(std::size_t index)
    {
        return [this, index, submitted = Clock::now()] noexcept
        { Queue.at(index) = Nanoseconds(Clock::now() - submitted).count(); };
    }

    [[nodiscard]] bool Valid() const
    {
        return Submitted == kTasks && Terminal == Submitted &&
               std::ranges::all_of(Queue, [](double delay) { return delay >= 0; });
    }

    void ObserveHeap(bool warmup)
    {
        if (warmup)
        {
            Peak = std::max(Peak, AllocatedBytes());
        }
    }
};

void Serial(Sample& sample, bool warmup)
{
    // 三种图的提交顺序都是合法的串行拓扑序，无调度器和依赖存储。
    const auto start = Clock::now();
    for (std::size_t index = 0; index < kTasks; ++index)
    {
        const auto body = sample.Body(index);
        ++sample.Submitted;
        body();
        ++sample.Terminal;
    }
    sample.Elapsed = Clock::now() - start;
    sample.ObserveHeap(warmup);
}

void Direct(Sample& sample, bool warmup, Shape shape, std::size_t workers)
{
    auto executor = std::make_unique<tf::Executor>(workers);
    std::vector<tf::AsyncTask> handles;
    handles.reserve(kTasks);
    const auto start = Clock::now();
    for (std::size_t index = 0; index < kTasks; ++index)
    {
        auto body = sample.Body(index);
        if (shape == Shape::kChain && index > 0)
        {
            handles.push_back(executor->silent_dependent_async(body, handles.back()));
        }
        else if (shape == Shape::kFanIn && index == kTasks - 1)
        {
            handles.push_back(executor->silent_dependent_async(body, handles.begin(), handles.end()));
        }
        else
        {
            handles.push_back(executor->silent_dependent_async(body));
        }
        ++sample.Submitted;
    }
    sample.ObserveHeap(warmup);
    executor->wait_for_all();
    sample.Terminal =
        static_cast<std::size_t>(std::ranges::count_if(handles, [](const auto& task) { return task.is_done(); }));
    handles.clear();
    const auto stop = Clock::now();
    sample.Elapsed = stop - start;
    executor.reset();
    sample.Exit = Clock::now() - stop;
}

void Scheduled(Sample& sample, bool warmup, Shape shape, std::size_t workers)
{
    auto scheduler = TaskScheduler::Create({.Workers = workers, .Capacity = kTasks});
    if (!scheduler)
    {
        return;
    }
    auto& pool = **scheduler;
    std::vector<TaskTicket> tickets;
    tickets.reserve(kTasks);
    const auto start = Clock::now();
    for (std::size_t index = 0; index < kTasks; ++index)
    {
        TaskDesc desc{
            .Work = [body = sample.Body(index)](const std::stop_token&) noexcept -> Status
            {
                body();
                return {};
            },
        };
        if (shape == Shape::kChain && index > 0)
        {
            desc.Prerequisites.push_back(tickets.back());
        }
        else if (shape == Shape::kFanIn && index == kTasks - 1)
        {
            desc.Prerequisites = tickets;
        }
        const auto handle = pool.Submit(std::move(desc));
        if (!handle)
        {
            return;
        }
        tickets.push_back(handle->Ticket());
        ++sample.Submitted;
    }
    sample.ObserveHeap(warmup);
    const auto deadline = start + std::chrono::seconds{30};
    while (sample.Terminal < kTasks)
    {
        const auto delivered = pool.PumpCompletions(kTasks);
        if (!delivered || Clock::now() >= deadline)
        {
            return;
        }
        sample.Terminal += *delivered;
        if (*delivered == 0)
        {
            std::this_thread::yield();
        }
    }
    tickets.clear();
    const auto stop = Clock::now();
    sample.Elapsed = stop - start;
    if (!pool.TryClose())
    {
        sample.Terminal = 0;
        return;
    }
    scheduler->reset();
    sample.Exit = Clock::now() - stop;
}

[[nodiscard]] Sample Run(Backend backend, Shape shape, std::size_t workers, bool warmup)
{
    Sample sample;
    sample.ObserveHeap(warmup);
    switch (backend)
    {
    case Backend::kSerial:
        Serial(sample, warmup);
        break;
    case Backend::kTaskflow:
        Direct(sample, warmup, shape, workers);
        break;
    case Backend::kScheduler:
        Scheduled(sample, warmup, shape, workers);
        break;
    }
    sample.ObserveHeap(warmup);
    return sample;
}

void Task(benchmark::State& state, Backend backend, Shape shape)
{
    const auto workers = static_cast<std::size_t>(state.range(0));
    const auto warmup = Run(backend, shape, workers, true);
    if (!warmup.Valid() || warmup.Peak == 0)
    {
        state.SkipWithError("Task warmup failed");
        return;
    }
    for (const auto ignored : state)
    {
        (void)ignored;
        auto sample = Run(backend, shape, workers, false);
        if (!sample.Valid() || sample.Elapsed.count() <= 0)
        {
            state.SkipWithError("Task count or elapsed time mismatch");
            break;
        }
        state.SetIterationTime(std::chrono::duration<double>(sample.Elapsed).count());
        std::ranges::sort(sample.Queue);
        state.counters["ns_per_task"] = sample.Elapsed.count() / kTasks;
        state.counters["tasks_per_second"] = 1.0e9 * kTasks / sample.Elapsed.count();
        state.counters["queue_p95_ns"] = sample.Queue.at((kTasks * 95 / 100) - 1);
        state.counters["queue_p99_ns"] = sample.Queue.at((kTasks * 99 / 100) - 1);
        state.counters["peak_allocated_bytes"] = static_cast<double>(warmup.Peak);
        state.counters["exit_ns"] = sample.Exit.count();
        state.counters["submitted"] = static_cast<double>(sample.Submitted);
        state.counters["terminal"] = static_cast<double>(sample.Terminal);
    }
}

BENCHMARK_CAPTURE(Task, SerialEmpty, Backend::kSerial, Shape::kEmpty)->Arg(1)->Arg(4)->Iterations(1)->UseManualTime();
BENCHMARK_CAPTURE(Task, SerialChain, Backend::kSerial, Shape::kChain)->Arg(1)->Arg(4)->Iterations(1)->UseManualTime();
BENCHMARK_CAPTURE(Task, SerialFanIn, Backend::kSerial, Shape::kFanIn)->Arg(1)->Arg(4)->Iterations(1)->UseManualTime();
BENCHMARK_CAPTURE(Task, TaskflowEmpty, Backend::kTaskflow, Shape::kEmpty)
    ->Arg(1)
    ->Arg(4)
    ->Iterations(1)
    ->UseManualTime();
BENCHMARK_CAPTURE(Task, TaskflowChain, Backend::kTaskflow, Shape::kChain)
    ->Arg(1)
    ->Arg(4)
    ->Iterations(1)
    ->UseManualTime();
BENCHMARK_CAPTURE(Task, TaskflowFanIn, Backend::kTaskflow, Shape::kFanIn)
    ->Arg(1)
    ->Arg(4)
    ->Iterations(1)
    ->UseManualTime();
BENCHMARK_CAPTURE(Task, SchedulerEmpty, Backend::kScheduler, Shape::kEmpty)
    ->Arg(1)
    ->Arg(4)
    ->Iterations(1)
    ->UseManualTime();
BENCHMARK_CAPTURE(Task, SchedulerChain, Backend::kScheduler, Shape::kChain)
    ->Arg(1)
    ->Arg(4)
    ->Iterations(1)
    ->UseManualTime();
BENCHMARK_CAPTURE(Task, SchedulerFanIn, Backend::kScheduler, Shape::kFanIn)
    ->Arg(1)
    ->Arg(4)
    ->Iterations(1)
    ->UseManualTime();
} // namespace
} // namespace pg::task
