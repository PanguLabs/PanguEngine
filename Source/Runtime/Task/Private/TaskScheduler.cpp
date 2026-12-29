#include <TaskScheduler.h>

#include "TaskGraph.h"
#include "TaskflowExecutor.h"

#include <Check.h>
#include <Result.h>
#include <TaskError.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace pg::task
{
namespace
{
constexpr std::size_t kMaximumWorkers = 256;
constexpr std::size_t kMaximumCapacity = 65536;
using Clock = std::chrono::steady_clock;

[[nodiscard]] bool IsTerminal(TaskState state) noexcept
{
    return state != TaskState::kQueued && state != TaskState::kRunning;
}
} // namespace

struct TaskScheduler::Impl
{
    explicit Impl(SchedulerDesc desc)
        : Graph(std::make_shared<detail::TaskGraph>(desc.Capacity))
        , Workers(desc.Workers)
        , Executor(std::make_unique<detail::TaskflowExecutor>(desc.Workers))
    {
    }

    [[nodiscard]] Status CheckHost() const noexcept
    {
        if (std::this_thread::get_id() != Graph->HostThread)
        {
            return std::unexpected(MakeTaskError(TaskError::kWrongThread));
        }
        if (Graph->HostActive)
        {
            return std::unexpected(MakeTaskError(TaskError::kReentrant));
        }
        return {};
    }

    // 在图锁内只投递运行许可。Worker 真正可运行时才决定领取哪个就绪项。
    void Dispatch()
    {
        while (Active < Workers && Reserved < Graph->Ready.Size())
        {
            ++Active;
            ++Reserved;
            Executor->Submit([this] noexcept { RunWorker(); });
        }
    }

    void RunWorker() noexcept
    {
        std::unique_lock lock(Graph->Mutex);
        --Reserved;
        while (auto* node = Graph->Ready.Pop())
        {
            Execute(*node, lock);
        }
        --Active;
    }

    void Execute(detail::TaskNode& node, std::unique_lock<std::mutex>& lock) noexcept
    {
        Graph->Start(node);
        lock.unlock();
        const auto result = node.Desc.Work(node.Stop.get_token());
        node.Desc.Work = nullptr;
        lock.lock();
        Graph->Finish(node, result);
        Dispatch();
    }

    // 单步与等待共用同一闭包。只有宿主可进入，期间禁止 Pump，闭包内节点不会被回收。
    [[nodiscard]] Result<Progress> Drive(const TaskTicket& ticket, std::optional<Clock::time_point> deadline,
                                         TaskOutcome& outcome) noexcept
    {
        if (const auto status = CheckHost(); !status)
        {
            return std::unexpected(status.error());
        }
        std::unique_lock lock(Graph->Mutex);
        auto* target = Graph->Resolve(ticket);
        if (target == nullptr)
        {
            return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
        }
        Graph->HostActive = true;
        Graph->Track(*target);
        const auto progress = AdvanceTracked(*target, deadline, lock);
        outcome = target->Outcome;
        Graph->EndTracking();
        Graph->HostActive = false;
        return progress;
    }

    [[nodiscard]] Result<Progress> AdvanceTracked(const detail::TaskNode& target,
                                                  std::optional<Clock::time_point> deadline,
                                                  std::unique_lock<std::mutex>& lock) noexcept
    {
        while (!IsTerminal(target.Outcome.State))
        {
            if (deadline && Clock::now() >= *deadline)
            {
                return std::unexpected(MakeTaskError(TaskError::kTimedOut));
            }
            if (auto* node = Graph->TakeDirected())
            {
                Execute(*node, lock);
                if (!deadline && !IsTerminal(target.Outcome.State))
                {
                    return Progress::kAdvanced;
                }
                continue;
            }
            if (!Graph->AwaitingWork())
            {
                return std::unexpected(MakeTaskError(TaskError::kNoProgress));
            }
            if (!deadline)
            {
                return Progress::kWaiting;
            }
            const auto sequence = Graph->ProgressSequence;
            if (!Graph->Changed.wait_until(lock, *deadline, [&] { return sequence != Graph->ProgressSequence; }))
            {
                return std::unexpected(MakeTaskError(TaskError::kTimedOut));
            }
        }
        return target.Outcome.State == TaskState::kCancelled ? Progress::kCancelled : Progress::kCompleted;
    }

    std::shared_ptr<detail::TaskGraph> Graph;
    std::size_t Workers;
    std::size_t Active{};
    std::size_t Reserved{};
    std::unique_ptr<detail::TaskflowExecutor> Executor;
};

TaskHandle::TaskHandle(std::shared_ptr<detail::TaskControl> control) noexcept
    : Control(std::move(control))
{
}

TaskHandle::~TaskHandle() = default;
TaskHandle::TaskHandle(TaskHandle&&) noexcept = default;
TaskHandle& TaskHandle::operator=(TaskHandle&&) noexcept = default;

TaskState TaskHandle::Inspect() const noexcept { return Control ? Control->State.load() : TaskState::kCancelled; }

TaskTicket TaskHandle::Ticket() const noexcept
{
    TaskTicket ticket;
    ticket.Control = Control;
    return ticket;
}

Status TaskHandle::Cancel() noexcept
{
    const auto control = Control;
    if (!control)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
    }
    if (const auto graph = control->Owner.lock())
    {
        graph->Cancel(*control);
    }
    return {};
}

Status TaskHandle::RevokeCompletion() noexcept
{
    if (Control)
    {
        if (const auto graph = Control->Owner.lock())
        {
            return graph->Revoke(*Control);
        }
    }
    return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
}

TaskScheduler::TaskScheduler(SchedulerDesc desc)
    : Data(std::make_unique<Impl>(desc))
{
}

TaskScheduler::~TaskScheduler()
{
    PG_CHECK(std::this_thread::get_id() == Data->Graph->HostThread,
             "TaskScheduler must be destroyed on its host thread");
    if (const auto status = TryClose(); !status)
    {
        Data->Executor->WaitForAll();
        PG_CHECK(PumpCompletions(kMaximumCapacity), "TaskScheduler completion drain failed");
        PG_CHECK(TryClose(), "TaskScheduler must outlive its completion callbacks");
    }
}

Result<std::unique_ptr<TaskScheduler>> TaskScheduler::Create(SchedulerDesc desc)
{
    if (desc.Workers == 0 || desc.Workers > kMaximumWorkers || desc.Capacity == 0 || desc.Capacity > kMaximumCapacity)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidDescription));
    }
    return std::unique_ptr<TaskScheduler>(new TaskScheduler(desc));
}

Result<TaskHandle> TaskScheduler::Submit(TaskDesc desc)
{
    if (!desc.Work || desc.Priority > Priority::kBackground)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidDescription));
    }
    auto control = std::make_shared<detail::TaskControl>();
    control->Owner = Data->Graph;
    auto node = std::make_unique<detail::TaskNode>(std::move(desc));
    node->Control = control;
    const std::scoped_lock lock(Data->Graph->Mutex);
    if (const auto status = Data->Graph->Admit(node); !status)
    {
        return std::unexpected(status.error());
    }
    Data->Dispatch();
    return TaskHandle{std::move(control)};
}

Status TaskScheduler::CheckHostProgress() const noexcept
{
    if (const auto status = Data->CheckHost(); !status)
    {
        return status;
    }
    const std::scoped_lock lock(Data->Graph->Mutex);
    if (Data->Graph->Closing)
    {
        return std::unexpected(MakeTaskError(TaskError::kClosed));
    }
    return {};
}

Status TaskScheduler::SetPriority(const TaskTicket& ticket, Priority priority) noexcept
{
    if (priority > Priority::kBackground)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidDescription));
    }
    const std::scoped_lock lock(Data->Graph->Mutex);
    auto* node = Data->Graph->Resolve(ticket);
    if (node == nullptr)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
    }
    Data->Graph->Ready.Reprioritize(*node, priority);
    return {};
}

Result<Progress> TaskScheduler::Advance(const TaskTicket& ticket) noexcept
{
    TaskOutcome outcome{};
    const auto progress = Data->Drive(ticket, {}, outcome);
    if (progress && outcome.State == TaskState::kFailed && outcome.Failure)
    {
        return std::unexpected(*outcome.Failure);
    }
    return progress;
}

Result<TaskOutcome> TaskScheduler::Wait(const TaskTicket& ticket, Clock::time_point deadline) noexcept
{
    TaskOutcome outcome{};
    if (const auto progress = Data->Drive(ticket, deadline, outcome); !progress)
    {
        return std::unexpected(progress.error());
    }
    return outcome;
}

Result<std::size_t> TaskScheduler::PumpCompletions(std::size_t limit) noexcept
{
    if (const auto status = Data->CheckHost(); !status)
    {
        return std::unexpected(status.error());
    }
    auto& graph = *Data->Graph;
    graph.HostActive = true;
    std::size_t delivered{};
    for (; delivered < limit; ++delivered)
    {
        auto* node = graph.TakeCompletion();
        if (node == nullptr)
        {
            break;
        }
        if (!node->Revoked && node->Desc.Completion)
        {
            node->Desc.Completion(node->Outcome);
        }
        graph.Release(*node);
    }
    graph.HostActive = false;
    return delivered;
}

Status TaskScheduler::ReleaseCompletion(const TaskTicket& ticket) noexcept
{
    if (const auto status = Data->CheckHost(); !status)
    {
        return status;
    }
    auto& graph = *Data->Graph;
    std::unique_lock lock(graph.Mutex);
    auto* node = graph.Resolve(ticket);
    if (node == nullptr)
    {
        return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
    }
    if (node->Desc.Completion || !IsTerminal(node->Outcome.State))
    {
        return std::unexpected(MakeTaskError(TaskError::kBusy));
    }
    graph.Completions.erase(std::ranges::find(graph.Completions, node));
    node->Delivering = true;
    lock.unlock();
    graph.HostActive = true;
    graph.Release(*node);
    graph.HostActive = false;
    return {};
}

TaskCounts TaskScheduler::InspectCounts() const noexcept
{
    auto& graph = *Data->Graph;
    const std::scoped_lock lock(graph.Mutex);
    TaskCounts counts{.PendingDelivery = graph.Completions.size(), .Destroying = graph.Destroying};
    for (const auto& [control, node] : graph.Nodes)
    {
        if (node->Delivering)
        {
            ++counts.Destroying;
        }
        else if (node->Outcome.State == TaskState::kQueued)
        {
            ++counts.Queued;
        }
        else if (node->Outcome.State == TaskState::kRunning)
        {
            ++counts.Running;
        }
    }
    return counts;
}

Status TaskScheduler::BeginClose() noexcept
{
    if (const auto status = Data->CheckHost(); !status)
    {
        return status;
    }
    auto& graph = *Data->Graph;
    std::unique_lock lock(graph.Mutex);
    auto stops = graph.BeginClose();
    // 先离开图锁，允许停止回调重入其他入口和在途许可退出。
    lock.unlock();
    graph.HostActive = true;
    for (auto& stop : stops)
    {
        stop.request_stop();
    }
    graph.HostActive = false;
    return {};
}

Status TaskScheduler::TryClose() noexcept
{
    if (const auto status = BeginClose(); !status)
    {
        return status;
    }
    {
        const std::scoped_lock lock(Data->Graph->Mutex);
        if (!Data->Graph->Empty())
        {
            return std::unexpected(MakeTaskError(TaskError::kBusy));
        }
    }
    Data->Executor.reset();
    return {};
}
} // namespace pg::task
