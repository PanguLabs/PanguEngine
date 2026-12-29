#include "AssetSourceAccess.h"
#include "IoDispatcher.h"
#include "LoadAttempt.h"
#include "LoadGraph.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <typeinfo>
#include <utility>

namespace pg::asset
{
Result<detail::External> AssetManager::LoadSynchronous(LoadSpec spec, const std::type_info& type)
{
    return Requests->LoadSynchronous(std::move(spec), type);
}

namespace detail
{
Result<External> RequestTable::LoadSynchronous(LoadSpec spec, const std::type_info& type)
{
    if (auto host = Records.CheckHost(); !host)
    {
        return std::unexpected(host.error());
    }
    if (SyncTarget == spec.Id)
    {
        return std::unexpected(MakeAssetError(AssetError::kDependencyCycle));
    }
    if (Driving || Records.Collecting)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kReentrant));
    }
    if (Records.Gate->Closing || Records.Blocked.contains(spec.Id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (auto status = Records.Config.Scheduler.get().CheckHostProgress(); !status)
    {
        return std::unexpected(status.error());
    }
    if (!Records.Matches(spec.Kind, type))
    {
        return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
    }

    const auto request = std::make_shared<LoadRequest>();
    request->Priority = task::Priority::kCritical;
    request->Report.Id = spec.Id;
    request->Report.ExpectedKind = spec.Kind;
    request->Report.Requested = std::move(spec);
    SyncTarget = request->Report.Id;
    Driving = true;
    auto status = Graph.TakeOver(request);
    Driving = false;
    SyncTarget.reset();

    External held;
    const std::scoped_lock lock(Records.Gate->Mutex);
    if (status && !request->Held.empty())
    {
        const auto acquired = Records.Acquire(*request->Held.front(), request->Report.Requested.Kind, type, &held);
        if (!acquired)
        {
            status = std::unexpected(acquired.error());
        }
    }
    request->DropLocked();
    if (!status)
    {
        return std::unexpected(status.error());
    }
    if (!held)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kNoProgress));
    }
    return held;
}

Status LoadGraph::TakeOver(const std::shared_ptr<LoadRequest>& request)
{
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        if (Records.Gate->Submitted == std::numeric_limits<std::uint64_t>::max())
        {
            return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
        }
        request->Serial = ++Records.Gate->Submitted;
        request->Report.Domain = Records.Config.Domain;
        request->Report.Batch = AssetSourceAccess::Batch(Records.SourceFor(request->Report.Id)).Value;
        Admit(request);
        if (request->Complete)
        {
            if (request->Report.Failure)
            {
                return std::unexpected(*request->Report.Failure);
            }
            return {};
        }
        SyncPlan = &Plans.at(request->Serial);
        AdmitPendingLocked();
    }

    // 先裁决旧尝试与本次提交间是否有需求空档。等待、投递与 Loader 调用都在锁外。
    Prune();
    const auto result = DriveTarget();
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        request->LastSubmission = Records.Gate->Submitted;
        request->Active = false;
    }
    Prune();
    for (const auto id : SyncPlan->Order)
    {
        if (const auto it = Active.find(id); it != Active.end())
        {
            RestorePriority(*it->second);
        }
    }
    SyncPlan = nullptr;
    Plans.erase(request->Serial);
    return result;
}

void LoadGraph::RestorePriority(LoadAttempt& attempt)
{
    auto priority = task::Priority::kBackground;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        for (const auto& entry : attempt.Demand)
        {
            if (entry != SyncPlan->Request && entry->Active && !entry->Cancelling)
            {
                priority = std::min(priority, entry->Priority);
            }
        }
    }
    attempt.SetPriority(priority);
}

Status LoadGraph::WaitForInput(LoadAttempt& attempt)
{
    constexpr auto kDeadline = std::chrono::steady_clock::time_point::max();
    if (attempt.Read)
    {
        auto block = Io->Wait(*attempt.Read, kDeadline);
        // 推进拒绝保留票据，业务失败已被领取，交给普通加载路径归档。
        if (!block && Io->EffectivePriority(*attempt.Read))
        {
            return std::unexpected(block.error());
        }
        attempt.Read.reset();
        attempt.Block.emplace(std::move(block));
    }
    if (!attempt.Reap(false) && attempt.Task)
    {
        if (auto result = attempt.Scheduler.Wait(attempt.Task->Ticket(), kDeadline); !result)
        {
            return std::unexpected(result.error());
        }
        if (!attempt.Reap(false))
        {
            return std::unexpected(task::MakeTaskError(task::TaskError::kNoProgress));
        }
    }
    return {};
}

Status LoadGraph::DriveTarget()
{
    std::map<ProductId, Waiters> demands;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        for (const auto id : SyncPlan->Order)
        {
            const auto* record = Records.Find(id);
            if (record != nullptr && record->Current)
            {
                continue;
            }
            for (const auto& [_, plan] : Plans)
            {
                if (plan.Request->Waiting() && plan.Contains(id))
                {
                    demands[id].push_back(plan.Request);
                }
            }
        }
    }
    for (const auto& [id, _] : demands)
    {
        if (const auto it = Active.find(id); it != Active.end())
        {
            it->second->SetPriority(task::Priority::kCritical);
        }
    }
    // 先定向回收链内已接纳的摘要和解码，避免父项占着唯一 Task 槽等待子项。
    for (const auto id : SyncPlan->Order)
    {
        if (const auto it = Active.find(id); it != Active.end())
        {
            if (auto status = WaitForInput(*it->second); !status)
            {
                return status;
            }
        }
    }

    // Order 为 Hard 后序。每项最多启动一次、提交一次解码、等待一次解码并装配一次。
    for (const auto id : SyncPlan->Order)
    {
        const auto demand = demands.find(id);
        if (demand == demands.end())
        {
            continue;
        }
        auto& waiting = demand->second;
        if (!Active.contains(id))
        {
            Progress(id, waiting);
        }
        if (const auto it = Active.find(id); it != Active.end())
        {
            if (auto status = WaitForInput(*it->second); !status)
            {
                return status;
            }
            Progress(id, waiting);
        }
        if (const auto it = Active.find(id); it != Active.end())
        {
            if (!it->second->Task && it->second->Block)
            {
                // 剩余槽被无关任务占用。本次同步退出，异步消费者保留已读块。
                return std::unexpected(task::MakeTaskError(task::TaskError::kCapacityExhausted));
            }
            if (auto status = WaitForInput(*it->second); !status)
            {
                return status;
            }
            Progress(id, std::move(waiting));
        }
        if (SyncPlan->Request->Report.Failure)
        {
            return std::unexpected(*SyncPlan->Request->Report.Failure);
        }
        if (Active.contains(id))
        {
            return std::unexpected(task::MakeTaskError(task::TaskError::kNoProgress));
        }
    }
    if (!SyncPlan->Request->Complete)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kNoProgress));
    }
    return {};
}
} // namespace detail
} // namespace pg::asset
