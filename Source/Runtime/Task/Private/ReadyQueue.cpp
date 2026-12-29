#include "ReadyQueue.h"

#include "TaskGraph.h"

#include <TaskScheduler.h>
#include <cstddef>
#include <iterator>
#include <utility>

namespace pg::task::detail
{
void ReadyQueue::Push(TaskNode& node)
{
    auto& level = ByPriority.at(std::to_underlying(node.Desc.Priority));
    level.push_back(&node);
    ByAge.push_back(&node);
    node.Position = QueuePosition{.Level = std::prev(level.end()), .Age = std::prev(ByAge.end())};
}

void ReadyQueue::Remove(TaskNode& node) noexcept
{
    if (!node.Position)
    {
        return;
    }
    ByPriority.at(std::to_underlying(node.Desc.Priority)).erase(node.Position->Level);
    ByAge.erase(node.Position->Age);
    node.Position.reset();
}

void ReadyQueue::Reprioritize(TaskNode& node, Priority priority) noexcept
{
    if (node.Position && node.Desc.Priority != priority)
    {
        auto& level = ByPriority.at(std::to_underlying(priority));
        level.splice(level.end(), ByPriority.at(std::to_underlying(node.Desc.Priority)), node.Position->Level);
    }
    node.Desc.Priority = priority;
}

TaskNode* ReadyQueue::Pop() noexcept
{
    if (ByAge.empty())
    {
        return nullptr;
    }
    constexpr std::size_t kPriorityBurst = 8;
    auto* node = ByAge.front();
    if (PriorityPops == kPriorityBurst)
    {
        PriorityPops = 0;
    }
    else
    {
        ++PriorityPops;
        for (const auto& level : ByPriority)
        {
            if (!level.empty())
            {
                node = level.front();
                break;
            }
        }
    }
    Remove(*node);
    return node;
}
} // namespace pg::task::detail
