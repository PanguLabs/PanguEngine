#pragma once

#include <Error.h>
#include <ModuleCodePin.h>
#include <ModuleIdentity.h>
#include <ModuleUse.h>
#include <PanguTaskExport.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <TaskFunction.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

namespace pg::task
{
namespace detail
{
struct TaskControl;
class TaskGraph;
} // namespace detail

struct SchedulerDesc
{
    std::size_t Workers{};
    std::size_t Capacity{};
};

enum class TaskState : std::uint8_t
{
    kQueued,
    kRunning,
    kSucceeded,
    kFailed,
    kCancelled,
};

struct TaskOutcome
{
    TaskState State{TaskState::kQueued};
    std::optional<Error> Failure;
};

enum class Priority : std::uint8_t
{
    kCritical,
    kHigh,
    kNormal,
    kLow,
    kBackground,
};

enum class Progress : std::uint8_t
{
    kCompleted,
    kAdvanced,
    kWaiting,
    kCancelled,
};

// 非拥有凭证。每次接纳生成独立控制块，完成项交付并清理后失效。
class TaskTicket final
{
public:
    TaskTicket() = default;

private:
    friend class TaskHandle;
    friend class detail::TaskGraph;
    std::weak_ptr<detail::TaskControl> Control;
};

// 由提交者在宿主取得。成员逆序析构，禁止覆盖赋值提前释放旧描述的保护。
class TaskProtection final
{
public:
    TaskProtection() = default;
    TaskProtection(module::ModuleUse use, module::ModuleCodePin pin) noexcept
        : Pin(std::move(pin))
        , Use(std::move(use))
    {
    }

    template <class T>
    TaskProtection(module::ModuleUse use, module::ModuleCodePin pin, module::ScopeBorrow<T> borrow)
        : Pin(std::move(pin))
        , Use(std::move(use))
        , BorrowOwner(borrow.Owner())
        , Borrow([held = std::move(borrow)] noexcept { (void)held; })
    {
    }
    ~TaskProtection() = default;
    TaskProtection(const TaskProtection&) = delete;
    TaskProtection& operator=(const TaskProtection&) = delete;
    TaskProtection(TaskProtection&&) noexcept = default;
    TaskProtection& operator=(TaskProtection&&) = delete;

    // 部分保护可独立归还。只查询仍在持有的凭证，不调用捕获代码。
    [[nodiscard]] bool Protects(module::ModuleId provider) const noexcept
    {
        return provider.IsValid() &&
               (Use.Owner() == provider || Pin.Owner() == provider || (Borrow && BorrowOwner == provider));
    }

private:
    module::ModuleCodePin Pin;
    module::ModuleUse Use;
    module::ModuleId BorrowOwner{};
    // 仅借助拥有型擦除保存异构借用，不调用此闭包。
    detail::TaskFunction<void() noexcept> Borrow;
};

struct TaskCounts
{
    std::size_t Queued{};
    std::size_t Running{};
    std::size_t PendingDelivery{};
    std::size_t Destroying{};
};

struct TaskDesc
{
    // 排在最前，确保拒绝和正常清理都最后释放。
    // 聚合提交允许省略保护，避免触发 -Wmissing-designated-field-initializers。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    TaskProtection Protection{};
    // 停止令牌的使用限于工作体调用期间。
    detail::TaskFunction<Status(std::stop_token) noexcept> Work;
    // 可省略，非空时由宿主线程调用一次。
    detail::TaskFunction<void(TaskOutcome) noexcept> Completion{nullptr};
    // 必须来自同一调度器。去重后按声明顺序选首错，失败优先于取消。
    // 保留聚合的显式默认值，允许省略该字段而不触发 -Wmissing-designated-field-initializers。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<TaskTicket> Prerequisites{};
    task::Priority Priority{task::Priority::kNormal};
};

class PG_TASK_API TaskHandle final
{
public:
    ~TaskHandle();
    TaskHandle(TaskHandle&&) noexcept;
    TaskHandle& operator=(TaskHandle&&) noexcept;
    TaskHandle(const TaskHandle&) = delete;
    TaskHandle& operator=(const TaskHandle&) = delete;

    // 移动后的 Handle 观察为 kCancelled。
    [[nodiscard]] TaskState Inspect() const noexcept;
    [[nodiscard]] TaskTicket Ticket() const noexcept;
    // 请求协作式取消，已终结的任务保持原终态。
    [[nodiscard]] Status Cancel() noexcept;
    // 与宿主领取完成项串行。已领取返回 Busy，不影响任务执行和内部清理。
    [[nodiscard]] Status RevokeCompletion() noexcept;

private:
    friend class TaskScheduler;
    explicit TaskHandle(std::shared_ptr<detail::TaskControl> control) noexcept;

    std::shared_ptr<detail::TaskControl> Control;
};

class PG_TASK_API TaskScheduler final
{
public:
    // 创建线程即为宿主线程，负责 PumpCompletions、TryClose 和析构。
    [[nodiscard]] static Result<std::unique_ptr<TaskScheduler>> Create(SchedulerDesc desc);
    // 析构会同步排空剩余工作并交付完成项。回调不得析构所属调度器。
    ~TaskScheduler();
    TaskScheduler(const TaskScheduler&) = delete;
    TaskScheduler& operator=(const TaskScheduler&) = delete;
    TaskScheduler(TaskScheduler&&) = delete;
    TaskScheduler& operator=(TaskScheduler&&) = delete;

    // 支持并发提交。任务占用容量直到完成项与捕获值都已清理。
    [[nodiscard]] Result<TaskHandle> Submit(TaskDesc desc);
    // 供上层宿主在等待外部输入前检查线程、重入与停接纳状态。
    [[nodiscard]] Status CheckHostProgress() const noexcept;
    // 允许并发调整，已运行的任务不抢占。
    [[nodiscard]] Status SetPriority(const TaskTicket& ticket, Priority priority) noexcept;
    // 仅宿主可调用，禁止重入。只执行目标或前置的 CPU 工作，不交付完成项。
    // Advance 至多执行一个工作体，目标业务失败由 Result 返回。
    [[nodiscard]] Result<Progress> Advance(const TaskTicket& ticket) noexcept;
    // 截止时间限制开始下一项工作和等待，不中断已开始的工作体。
    [[nodiscard]] Result<TaskOutcome> Wait(const TaskTicket& ticket,
                                           std::chrono::steady_clock::time_point deadline) noexcept;
    // 交付至多 limit 个完成项，包含未提供回调的任务。
    [[nodiscard]] Result<std::size_t> PumpCompletions(std::size_t limit) noexcept;
    // 仅宿主。定向回收没有完成回调的终态，不领取队列里的其他任务。
    [[nodiscard]] Status ReleaseCompletion(const TaskTicket& ticket) noexcept;
    // 可并发取得快照。待交付包括尚未调用回调的终态，析构包括宿主正在交付的项。
    [[nodiscard]] TaskCounts InspectCounts() const noexcept;
    // 停止接纳，取消未开始的工作，向运行中的任务请求协作停止。
    // 等待前置的任务仍汇合全部前置终态。宿主排空完成项后可重试关闭。
    [[nodiscard]] Status BeginClose() noexcept;
    [[nodiscard]] Status TryClose() noexcept;

private:
    explicit TaskScheduler(SchedulerDesc desc);

    struct Impl;
    std::unique_ptr<Impl> Data;
};
} // namespace pg::task
