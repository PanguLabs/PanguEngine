#pragma once

#include "ReadyQueue.h"

#include <Result.h>
#include <TaskScheduler.h>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pg::task::detail
{
struct TaskControl
{
    std::weak_ptr<TaskGraph> Owner;
    std::atomic<TaskState> State{TaskState::kQueued};
};

struct Successor
{
    TaskNode* Node;
    std::size_t Order;
};

struct TaskNode
{
    explicit TaskNode(TaskDesc&& desc)
        : Desc(std::move(desc))
    {
    }
    std::shared_ptr<TaskControl> Control;
    TaskDesc Desc;
    std::stop_source Stop;
    std::optional<QueuePosition> Position;
    std::vector<Successor> Successors;
    std::size_t Remaining{};
    bool Cancelled{};
    bool Revoked{};
    bool Delivering{};
    std::optional<std::size_t> FirstFailure;
    TaskOutcome Outcome{.State = TaskState::kQueued, .Failure = {}};
};

// 图中仅保存未交付节点。除 Handle 的原子观察、宿主线程专用状态外，所有访问持有 Mutex。
class TaskGraph final
{
public:
    explicit TaskGraph(std::size_t capacity);
    [[nodiscard]] TaskNode* Resolve(const TaskTicket& ticket) const noexcept;
    [[nodiscard]] Status Admit(std::unique_ptr<TaskNode>& task);
    void Cancel(TaskControl& control) noexcept;
    [[nodiscard]] Status Revoke(TaskControl& control) noexcept;
    [[nodiscard]] std::vector<std::stop_source> BeginClose();
    void Start(TaskNode& node) noexcept;
    void Finish(TaskNode& node, const Status& result) noexcept;
    [[nodiscard]] TaskNode* TakeCompletion() noexcept;
    void Release(TaskNode& node) noexcept;
    [[nodiscard]] bool Empty() const noexcept { return Nodes.empty() && Destroying == 0; }

    void Track(TaskNode& target);
    [[nodiscard]] TaskNode* TakeDirected() noexcept;
    [[nodiscard]] bool AwaitingWork() const noexcept { return TrackedRunning != 0; }
    void EndTracking() noexcept;

private:
    friend class pg::task::TaskScheduler;
    std::thread::id HostThread{std::this_thread::get_id()};
    bool HostActive{};
    std::mutex Mutex;
    ReadyQueue Ready;
    std::condition_variable Changed;
    std::size_t ProgressSequence{};
    std::size_t TrackedRunning{};

    static void Observe(TaskNode& node, const TaskOutcome& outcome, std::size_t order) noexcept;
    void ResolvePending(TaskNode& node);
    void Publish(TaskNode& node);
    void Propagate(std::size_t index);

    std::size_t Capacity;
    std::size_t Destroying{};
    bool Closing{};
    std::unordered_map<TaskControl*, std::unique_ptr<TaskNode>> Nodes;
    std::deque<TaskNode*> Completions;
    std::unordered_set<TaskNode*> Tracked;
    std::vector<TaskNode*> Directed;
};
} // namespace pg::task::detail
