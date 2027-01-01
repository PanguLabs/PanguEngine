#include "PreviewBuildQueue.h"

#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <atomic>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <random>
#include <stop_token>
#include <string>
#include <utility>

namespace pg::editor
{
namespace
{
[[nodiscard]] std::uint64_t NextSession()
{
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

[[nodiscard]] std::string NewBatch()
{
    std::random_device entropy;
    std::uniform_int_distribution<std::uint64_t> bits;
    return std::format("{:016x}{:016x}", bits(entropy) | 1ULL, bits(entropy));
}
} // namespace

struct PreviewBuildQueue::Delivery
{
    PreviewStamp Expected;
    std::optional<PreviewResult> Result;
};

PreviewBuildQueue::PreviewBuildQueue(Worker worker, task::TaskProtection protection)
    : Protection(std::move(protection))
    , Run(std::move(worker))
    , Session(NextSession())
{
}

PreviewBuildQueue::~PreviewBuildQueue() { [[maybe_unused]] const auto closed = Drain(); }

pg::Result<PreviewStamp> PreviewBuildQueue::Submit(PreviewRequest request)
{
    if (Session == 0 || !Run)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kClosed));
    }
    if (!Scheduler)
    {
        auto created = task::TaskScheduler::Create({.Workers = 3, .Capacity = 6});
        if (!created)
        {
            return std::unexpected(created.error());
        }
        Scheduler = std::move(*created);
    }
    if (const auto pumped = Scheduler->PumpCompletions(6); !pumped)
    {
        return std::unexpected(pumped.error());
    }
    auto slot = std::make_shared<Delivery>();
    slot->Expected = {
        .Session = Session,
        .Revision = request.Revision,
        .Attempt = ++Attempt,
        .Fingerprint = request.Fingerprint,
        .Batch = NewBatch(),
        .Target = request.Tools.Target,
    };
    auto const finished = std::make_shared<std::optional<PreviewResult>>();
    const auto submitted = Scheduler->Submit({
        .Work = [run = Run, request = std::move(request), stamp = slot->Expected,
                 finished](std::stop_token stop) mutable noexcept -> pg::Status
        {
            request.Stop = std::move(stop);
            finished->emplace(run(request, stamp));
            return {};
        },
        .Completion =
            [delivery = std::weak_ptr{slot}, finished](task::TaskOutcome outcome) noexcept
        {
            // 宿主只保留最新提交的交付权。旧回报和关窗后的回报只析构。
            if (auto const live = delivery.lock(); live && outcome.State == task::TaskState::kSucceeded && *finished &&
                                                   (*finished)->Stamp == live->Expected)
            {
                live->Result = std::move(*finished);
            }
        },
        .Priority = task::Priority::kBackground,
    });
    if (!submitted)
    {
        return std::unexpected(submitted.error());
    }
    Current = std::move(slot);
    return Current->Expected;
}

bool PreviewBuildQueue::Idle()
{
    if (!Scheduler)
    {
        return true;
    }
    if (!Scheduler->PumpCompletions(6))
    {
        return false;
    }
    const auto counts = Scheduler->InspectCounts();
    return counts.Queued == 0 && counts.Running == 0 && counts.PendingDelivery == 0 && counts.Destroying == 0;
}

std::optional<PreviewResult> PreviewBuildQueue::TakeCurrent()
{
    if (!Current || !Scheduler->PumpCompletions(6) || !Current->Result)
    {
        return {};
    }
    return std::move(std::exchange(Current, {})->Result);
}

void PreviewBuildQueue::NewSession()
{
    if (Session != 0)
    {
        Current.reset();
        Session = NextSession();
    }
}

void PreviewBuildQueue::BeginClose()
{
    Current.reset();
    Session = 0;
    if (Scheduler)
    {
        [[maybe_unused]] const auto cancelled = Scheduler->BeginClose();
    }
}

pg::Status PreviewBuildQueue::Drain()
{
    BeginClose();
    // 调度器析构在创建线程等待在途任务并清理所有完成捕获，最后才释放代码保护。
    Scheduler.reset();
    Run = {};
    Protection.reset();
    return {};
}
} // namespace pg::editor
