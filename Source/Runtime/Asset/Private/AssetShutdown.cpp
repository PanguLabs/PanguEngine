#include "AssetSourceAccess.h"
#include "IoDispatcher.h"
#include "LoadAttempt.h"
#include "LoaderRegistry.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <Check.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace pg::asset
{
Status AssetManager::BeginClose() { return Requests->BeginClose(); }
Status AssetManager::TryClose(DrainReport& report) { return Requests->Drain(module::ModuleId(), report); }
Status AssetManager::DrainLoader(module::ModuleId provider, DrainReport& report)
{
    if (!provider.IsValid())
    {
        report.Blockers.clear();
        return std::unexpected(MakeAssetError(AssetError::kMissingLoader));
    }
    return Requests->Drain(provider, report);
}

namespace detail
{
void RequestTable::RevokeLocked(module::ModuleId provider, const std::set<ProductId>* affected,
                                std::vector<std::unique_ptr<Delivery>>& revoked)
{
    for (const auto& [_, group] : Entries)
    {
        bool revoke = affected == nullptr;
        for (auto& item : group->Items)
        {
            if (affected != nullptr && !affected->contains(item.Report.Requested.Id) &&
                !affected->contains(item.Report.Id))
            {
                continue;
            }
            revoke = true;
            if (item.Active && !item.Complete)
            {
                item.Report.Stage = LoadStage::kCancelled;
                item.Report.Failure = MakeAssetError(AssetError::kCancelled);
                item.FinishLocked(item.Report);
            }
        }
        // 通知与产品提供方可不同。仅撤销通知时不改变请求及其已取得的结果。
        if (group->Notice &&
            (revoke || group->Notice->Options.Protection.Protects(provider) ||
             std::ranges::any_of(group->Notice->Leases, [&](const auto& lease) { return lease->Owner() == provider; })))
        {
            revoked.push_back(std::move(group->Notice));
        }
    }
}

Status RequestTable::BeginClose()
{
    if (auto host = Records.CheckHost(); !host)
    {
        return host;
    }
    if (Driving || Records.Collecting)
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kReentrant));
    }
    if (Records.Gate->Closing)
    {
        return {};
    }
    if (auto progress = Records.Config.Scheduler.get().CheckHostProgress(); !progress)
    {
        return progress;
    }

    Driving = true;
    std::vector<std::unique_ptr<Delivery>> revoked;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        Records.Gate->Closing = true;
        Clients.clear();
        RevokeLocked(module::ModuleId(), nullptr, revoked);
        Graph.Pending.clear();
        Graph.Plans.clear();
        Graph.Failed.clear();
    }
    StopUpdates();
    GroupListener.reset();
    revoked.clear();
    Graph.Prune();
    Driving = false;
    return {};
}

Status RequestTable::Drain(module::ModuleId provider, DrainReport& report)
{
    report.Blockers.clear();
    const bool all = !provider.IsValid();
    if (auto status = all ? BeginClose() : CheckUpdate(); !status)
    {
        return status;
    }
    if (!Graph.Io)
    {
        return {};
    }
    std::set<ProductId> affected;
    if (!all)
    {
        if (auto stopped = Records.Config.Loaders->Stop(provider); !stopped)
        {
            return stopped;
        }
    }
    Driving = true;
    if (!all)
    {
        std::vector<std::unique_ptr<Delivery>> revoked;
        {
            const std::scoped_lock lock(Records.Gate->Mutex);
            StoppedProviders.insert(provider);
            affected = Records.BlockLoaderLocked(provider);
            RevokeLocked(provider, &affected, revoked);
            Graph.InvalidateLocked(affected);
        }
        // 完整目录票据不可在解除 Loader 访问入口后继续提交。
        StopUpdates(provider);
        revoked.clear();
    }
    // 析构或撤销可能重入并复用调用者的报告。内部判断只依赖本轮私有快照。
    DrainReport snapshot;
    auto status = FinishDrain(provider, all ? nullptr : &affected, snapshot);
    report = std::move(snapshot);
    Driving = false;
    return status;
}

Status RequestTable::FinishDrain(module::ModuleId provider, const std::set<ProductId>* affected, DrainReport& report)
{
    Graph.Prune();
    // 只回收本管理器的读取与校验。保留读取器，直到所有借用、解码和旧版本都已归还。
    if (auto pumped = Graph.Io->PumpCompletions(0); !pumped)
    {
        return std::unexpected(pumped.error());
    }
    Graph.Prune();
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        // 已撤回的请求在活跃尝试观察过提交序号后即可从等待图移除。
        std::erase_if(Graph.Pending, [](const auto& item) { return !item->Active || item->Complete; });
        std::erase_if(Graph.Plans, [](const auto& item) { return !item.second.Request->Waiting(); });
        for (const auto& attempt : Graph.Retiring)
        {
            if (attempt->Task && (affected == nullptr || attempt->Loader->Owner() == provider ||
                                  affected->contains(attempt->Product.Id)))
            {
                const auto& plan = attempt->Budget->Data->Plan;
                report.Blockers.push_back({
                    .Id = attempt->Product.Id,
                    .Provider = attempt->Loader->Owner(),
                    .Holder = DrainHolder::kDecode,
                    .Count = 1,
                    .Bytes = plan.ResidentBytes + plan.ScratchBytes,
                });
            }
        }
    }
    Records.DrainRecords(affected, provider, report);
    if (!report.Blockers.empty())
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (affected == nullptr)
    {
        PG_CHECK(Graph.Io->TryClose(), "Asset reads must be drained before closing IO");
        Graph.Io.reset();
        ReleaseInputs();
    }
    return {};
}
void RequestTable::ReleaseInputs()
{
    Entries.clear();
    Records.Origins.clear();
    Records.Sources.clear();
    AssetSourceAccess::Release(Records.Config.Source);
    Records.Config.Loaders.reset();
}
} // namespace detail
} // namespace pg::asset
