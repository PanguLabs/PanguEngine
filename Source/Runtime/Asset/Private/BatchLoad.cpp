#include "AssetSourceAccess.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetError.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <utility>

namespace pg::asset
{
Result<AssetLoadHandle> AssetManager::LoadBatch(std::span<const LoadSpec> specs, LoadOptions options)
{
    return LoadBatch(specs, BatchPolicy::kAllOrNothing, std::move(options));
}

Result<AssetLoadHandle> AssetManager::LoadBatch(std::span<const LoadSpec> specs, BatchPolicy policy,
                                                LoadOptions options)
{
    return Requests->SubmitBatch(specs, policy, std::move(options));
}

namespace detail
{
void LoadGroup::ReleaseLocked() noexcept
{
    Active = false;
    for (auto& item : Items)
    {
        if (item.Waiting())
        {
            item.LastSubmission = Gate->Submitted;
        }
        item.Active = false;
        item.DropLocked();
    }
}

void LoadGroup::FinishedLocked()
{
    if (--Remaining != 0)
    {
        return;
    }
    // 按输入顺序选首错。取消也撤回部分成功项，保留各项的原始诊断。
    if (!Failure && Policy == BatchPolicy::kAllOrNothing)
    {
        for (const auto& item : Items)
        {
            if (item.Report.Failure)
            {
                Failure = item.Report.Failure;
                break;
            }
        }
    }
    if (Failure)
    {
        for (auto& item : Items)
        {
            item.DropLocked();
        }
    }
}

Result<AssetLoadHandle> RequestTable::SubmitBatch(std::span<const LoadSpec> specs, BatchPolicy policy,
                                                  LoadOptions options, const LoadReport* retry)
{
    if (specs.empty() || policy > BatchPolicy::kAllowPartial || options.Priority > task::Priority::kBackground ||
        (retry != nullptr && specs.size() != 1))
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kInvalidDescription));
    }
    auto group = std::make_shared<LoadGroup>();
    group->Gate = Records.Gate;
    group->Client = options.Client;
    group->Policy = policy;
    group->Remaining = specs.size();
    group->Items.reserve(specs.size());
    for (const auto& spec : specs)
    {
        if (spec.Kind.empty())
        {
            return std::unexpected(task::MakeTaskError(task::TaskError::kInvalidDescription));
        }
        auto& item = group->Items.emplace_back();
        item.Group = group.get();
        item.Priority = options.Priority;
        item.Report.Id = spec.Id;
        item.Report.ExpectedKind = spec.Kind;
        item.Report.Requested = spec;
    }
    group->Notice = std::make_unique<Delivery>(Delivery{.Leases = {}, .Options = std::move(options)});
    const std::scoped_lock lock(group->Gate->Mutex);
    if (group->Gate->Closing || group->Client.Gate.lock() != Records.Gate || !Clients.contains(group->Client.Value) ||
        group->Client.Domain != Records.Config.Domain ||
        std::ranges::any_of(StoppedProviders,
                            [&](auto provider) { return group->Notice->Options.Protection.Protects(provider); }) ||
        std::ranges::any_of(specs, [&](const auto& spec) { return Records.Blocked.contains(spec.Id); }))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (specs.size() > std::numeric_limits<std::uint64_t>::max() - group->Gate->Submitted)
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    // 持同一把锁登记，整组只有单项 Retry 可能因旧报告失效而拒绝。
    for (auto& item : group->Items)
    {
        if (!Graph.EnqueueLocked({group, &item}, retry))
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
        }
        item.Report.Domain = Records.Config.Domain;
        item.Report.Batch = AssetSourceAccess::Batch(Records.SourceFor(item.Report.Id)).Value;
        item.Serial = ++group->Gate->Submitted;
    }
    Entries.emplace(group->Items.front().Serial, group);
    return AssetLoadHandle(std::move(group));
}
} // namespace detail
} // namespace pg::asset
