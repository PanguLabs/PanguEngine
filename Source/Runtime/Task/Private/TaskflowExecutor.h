#pragma once

#include <TaskFunction.h>
#include <cstddef>
#include <memory>

namespace tf
{
class Executor;
}

namespace pg::task::detail
{
class TaskflowExecutor final
{
public:
    explicit TaskflowExecutor(std::size_t workers);
    ~TaskflowExecutor();
    TaskflowExecutor(const TaskflowExecutor&) = delete;
    TaskflowExecutor& operator=(const TaskflowExecutor&) = delete;
    TaskflowExecutor(TaskflowExecutor&&) = delete;
    TaskflowExecutor& operator=(TaskflowExecutor&&) = delete;

    void Submit(TaskFunction<void() noexcept> work);
    void WaitForAll() noexcept;

private:
    std::unique_ptr<tf::Executor> Executor;
};
} // namespace pg::task::detail
