#include "TaskflowExecutor.h"

#include <TaskFunction.h>
#include <cstddef>
#include <memory>
#include <taskflow/core/async.hpp> // IWYU pragma: keep
#include <taskflow/core/executor.hpp>
#include <taskflow/utility/traits.hpp>
#include <utility>

namespace pg::task::detail
{
TaskflowExecutor::TaskflowExecutor(std::size_t workers)
    : Executor(std::make_unique<tf::Executor>(workers))
{
}

TaskflowExecutor::~TaskflowExecutor() = default;

void TaskflowExecutor::Submit(TaskFunction<void() noexcept> work)
{
    // Taskflow 的异步节点以 std::function 保存只执行一次的回调。
    Executor->silent_async([work = tf::MoC{std::move(work)}] mutable noexcept { work.get()(); });
}

void TaskflowExecutor::WaitForAll() noexcept { Executor->wait_for_all(); }
} // namespace pg::task::detail
