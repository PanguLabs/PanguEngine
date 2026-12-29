#include "TaskGraph.h"

#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <cstddef>
#include <expected>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pg::task::detail
{
TaskGraph::TaskGraph(std::size_t capacity)
    : Capacity(capacity)
{
}

TaskNode* TaskGraph::Resolve(const TaskTicket& ticket) const noexcept
{
    const auto control = ticket.Control.lock();
    const auto found = Nodes.find(control.get());
    return found == Nodes.end() ? nullptr : found->second.get();
}

Status TaskGraph::Admit(std::unique_ptr<TaskNode>& task)
{
    if (Closing)
    {
        return std::unexpected(MakeTaskError(TaskError::kClosed));
    }
    if (Nodes.size() + Destroying == Capacity)
    {
        return std::unexpected(MakeTaskError(TaskError::kCapacityExhausted));
    }

    // 先验证全部凭证再发布边。新节点只能依赖已接纳节点，因而不可能构成环。
    std::unordered_set<TaskNode*> seen;
    std::vector<TaskNode*> parents;
    for (const auto& ticket : task->Desc.Prerequisites)
    {
        auto* parent = Resolve(ticket);
        if (parent == nullptr)
        {
            return std::unexpected(MakeTaskError(TaskError::kInvalidHandle));
        }
        if (seen.insert(parent).second)
        {
            parents.push_back(parent);
        }
    }

    auto& node = *task;
    Nodes.emplace(node.Control.get(), std::move(task));
    // 不保留提交方传入的重复票据及其预留空间。
    std::vector<TaskTicket>{}.swap(node.Desc.Prerequisites);
    for (std::size_t order = 0; order < parents.size(); ++order)
    {
        auto& parent = *parents.at(order);
        if (parent.Outcome.State == TaskState::kQueued || parent.Outcome.State == TaskState::kRunning)
        {
            parent.Successors.push_back({.Node = &node, .Order = order});
            TaskTicket ticket;
            ticket.Control = parent.Control;
            node.Desc.Prerequisites.push_back(std::move(ticket));
            ++node.Remaining;
        }
        else
        {
            Observe(node, parent.Outcome, order);
        }
    }
    ResolvePending(node);
    return {};
}

void TaskGraph::Observe(TaskNode& node, const TaskOutcome& outcome, std::size_t order) noexcept
{
    if (outcome.State == TaskState::kFailed && (!node.FirstFailure || order < *node.FirstFailure))
    {
        node.FirstFailure = order;
        node.Outcome.Failure = outcome.Failure;
    }
    if (outcome.State == TaskState::kCancelled)
    {
        node.Cancelled = true;
    }
}

void TaskGraph::ResolvePending(TaskNode& node)
{
    if (node.Remaining != 0)
    {
        return;
    }
    if (node.FirstFailure)
    {
        node.Outcome.State = TaskState::kFailed;
    }
    else if (node.Cancelled || Closing)
    {
        node.Outcome = {.State = TaskState::kCancelled, .Failure = MakeTaskError(TaskError::kCancelled)};
    }
    else
    {
        Ready.Push(node);
        if (Tracked.contains(&node))
        {
            Directed.push_back(&node);
        }
        return;
    }
    Publish(node);
}

void TaskGraph::Publish(TaskNode& node)
{
    Completions.push_back(&node);
    node.Control->State.store(node.Outcome.State);
    if (Tracked.contains(&node))
    {
        // 每次跟踪仅覆盖已接纳的闭包，每节点只发布一次，序号不超过容量。
        ++ProgressSequence;
        Changed.notify_one();
    }
}

void TaskGraph::Propagate(std::size_t index)
{
    // 复用本次新增的完成项迭代传播，长链不递归。后继等到最后一个前置才终结。
    for (; index < Completions.size(); ++index)
    {
        auto& parent = *Completions.at(index);
        for (const auto& [child, order] : parent.Successors)
        {
            Observe(*child, parent.Outcome, order);
            --child->Remaining;
            ResolvePending(*child);
        }
        parent.Successors.clear();
    }
}

void TaskGraph::Start(TaskNode& node) noexcept
{
    if (Tracked.contains(&node))
    {
        ++TrackedRunning;
    }
    node.Outcome.State = TaskState::kRunning;
    node.Control->State.store(TaskState::kRunning);
}

void TaskGraph::Finish(TaskNode& node, const Status& result) noexcept
{
    if (Tracked.contains(&node))
    {
        --TrackedRunning;
    }
    if (node.Cancelled)
    {
        node.Outcome = {.State = TaskState::kCancelled, .Failure = MakeTaskError(TaskError::kCancelled)};
    }
    else if (!result)
    {
        node.Outcome = {.State = TaskState::kFailed, .Failure = result.error()};
    }
    else
    {
        node.Outcome = {.State = TaskState::kSucceeded, .Failure = {}};
    }
    Publish(node);
    Propagate(Completions.size() - 1);
}

void TaskGraph::Cancel(TaskControl& control) noexcept
{
    std::stop_source stop{std::nostopstate};
    {
        const std::scoped_lock lock(Mutex);
        const auto found = Nodes.find(&control);
        if (found == Nodes.end())
        {
            return;
        }
        auto& node = *found->second;
        if (node.Outcome.State == TaskState::kQueued)
        {
            node.Cancelled = true;
            if (node.Position)
            {
                Ready.Remove(node);
                ResolvePending(node);
                Propagate(Completions.size() - 1);
            }
            return;
        }
        if (node.Outcome.State != TaskState::kRunning || node.Cancelled)
        {
            return;
        }
        node.Cancelled = true;
        stop = node.Stop;
    }
    // request_stop 可能同步调用用户注册的停止回调。
    const bool host = std::this_thread::get_id() == HostThread;
    const bool nested = host && std::exchange(HostActive, true);
    stop.request_stop();
    if (host)
    {
        HostActive = nested;
    }
}

Status TaskGraph::Revoke(TaskControl& control) noexcept
{
    const std::scoped_lock lock(Mutex);
    const auto found = Nodes.find(&control);
    if (found == Nodes.end() || found->second->Delivering)
    {
        return std::unexpected(MakeTaskError(TaskError::kBusy));
    }
    found->second->Revoked = true;
    return {};
}

std::vector<std::stop_source> TaskGraph::BeginClose()
{
    std::vector<std::stop_source> stops;
    if (!Closing)
    {
        Closing = true;
        while (auto* node = Ready.Pop())
        {
            ResolvePending(*node);
            Propagate(Completions.size() - 1);
        }
        for (const auto& [control, node] : Nodes)
        {
            if (node->Outcome.State == TaskState::kRunning)
            {
                stops.push_back(node->Stop);
            }
        }
    }
    return stops;
}

TaskNode* TaskGraph::TakeCompletion() noexcept
{
    const std::scoped_lock lock(Mutex);
    if (Completions.empty())
    {
        return nullptr;
    }
    auto* node = Completions.front();
    Completions.pop_front();
    node->Delivering = true;
    return node;
}

void TaskGraph::Release(TaskNode& node) noexcept
{
    std::unique_ptr<TaskNode> retired;
    {
        const std::scoped_lock lock(Mutex);
        retired = std::move(Nodes.extract(node.Control.get()).mapped());
        ++Destroying;
    }
    // 在锁外按成员逆序析构结果、捕获、借用、业务使用和代码 Pin。期间仍计入容量。
    retired.reset();
    const std::scoped_lock lock(Mutex);
    --Destroying;
}

void TaskGraph::Track(TaskNode& target)
{
    ProgressSequence = 0;
    TrackedRunning = 0;
    std::vector<TaskNode*> stack{&target};
    Tracked.insert(&target);
    while (!stack.empty())
    {
        auto& node = *stack.back();
        stack.pop_back();
        if (node.Outcome.State == TaskState::kRunning)
        {
            ++TrackedRunning;
        }
        if (node.Position)
        {
            Directed.push_back(&node);
        }
        if (node.Remaining == 0)
        {
            continue;
        }
        for (const auto& ticket : node.Desc.Prerequisites)
        {
            auto* parent = Resolve(ticket);
            if (parent != nullptr && Tracked.insert(parent).second)
            {
                stack.push_back(parent);
            }
        }
    }
}

TaskNode* TaskGraph::TakeDirected() noexcept
{
    while (!Directed.empty())
    {
        auto* node = Directed.back();
        Directed.pop_back();
        if (node->Position)
        {
            Ready.Remove(*node);
            return node;
        }
    }
    return nullptr;
}

void TaskGraph::EndTracking() noexcept
{
    Directed.clear();
    Tracked.clear();
}
} // namespace pg::task::detail
