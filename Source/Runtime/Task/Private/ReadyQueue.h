#pragma once

#include <TaskScheduler.h>
#include <array>
#include <cstddef>
#include <list>

namespace pg::task::detail
{
struct TaskNode;

struct QueuePosition
{
    std::list<TaskNode*>::iterator Level;
    std::list<TaskNode*>::iterator Age;
};

// 只在图锁内操作。调整优先级时保留全局入队次序。
class ReadyQueue final
{
public:
    void Push(TaskNode& node);
    void Remove(TaskNode& node) noexcept;
    void Reprioritize(TaskNode& node, Priority priority) noexcept;
    [[nodiscard]] TaskNode* Pop() noexcept;
    [[nodiscard]] std::size_t Size() const noexcept { return ByAge.size(); }

private:
    static constexpr std::size_t kLevels = static_cast<std::size_t>(Priority::kBackground) + 1;
    std::array<std::list<TaskNode*>, kLevels> ByPriority;
    std::list<TaskNode*> ByAge;
    std::size_t PriorityPops{};
};
} // namespace pg::task::detail
