#include "LoadGraph.h"
#include "AssetSourceAccess.h"
#include "IoDispatcher.h"
#include "LoadAttempt.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetSource.h>
#include <Check.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pg::asset::detail
{
namespace
{
constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();

bool Cacheable(const LoadReport& report)
{
    return report.Failure && report.Failure->Domain() != task::kTaskErrorDomain &&
           *report.Failure != MakeAssetError(AssetError::kLimitExceeded) &&
           *report.Failure != MakeAssetError(AssetError::kCapacityExhausted) &&
           *report.Failure != MakeAssetError(AssetError::kCancelled) &&
           *report.Failure != MakeAssetError(AssetError::kBusy) &&
           *report.Failure != MakeAssetError(AssetError::kClosed);
}
} // namespace

// 接纳时检查完整 Catalog。运行时只沿本次请求真正等待的 Hard 边展开。
Status LoadGraph::Validate(const AssetSource& source)
{
    const auto& products = AssetSourceAccess::Products(source);
    std::map<ProductId, std::size_t> incoming;
    for (const auto& [id, product] : products)
    {
        incoming.try_emplace(id);
        for (const auto& edge : product.Dependencies)
        {
            if (edge.Load != LoadPolicy::kHard)
            {
                continue;
            }
            const auto* child = source.FindProduct(edge.Id);
            if (child == nullptr || child->Kind != edge.Kind)
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
            }
            auto& count = incoming[edge.Id];
            if (count == std::numeric_limits<std::size_t>::max())
            {
                return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
            }
            ++count;
        }
    }
    std::vector<ProductId> ready;
    for (const auto& [id, count] : incoming)
    {
        if (count == 0)
        {
            ready.push_back(id);
        }
    }
    while (!ready.empty())
    {
        const auto id = ready.back();
        ready.pop_back();
        incoming.erase(id);
        for (const auto& edge : products.at(id).Dependencies)
        {
            if (edge.Load == LoadPolicy::kHard && --incoming.at(edge.Id) == 0)
            {
                ready.push_back(edge.Id);
            }
        }
    }
    if (!incoming.empty())
    {
        return std::unexpected(MakeAssetError(AssetError::kDependencyCycle));
    }
    return {};
}

Status LoadPlan::Build(const RecordTable& source)
{
    struct Frame
    {
        ProductId Id;
        std::size_t Next{};
    };
    auto& report = Request->Report;
    std::vector<Frame> pending{{.Id = report.Id}};
    std::set<ProductId> visiting{report.Id};
    while (!pending.empty())
    {
        auto& frame = pending.back();
        const auto* info = source.FindProduct(frame.Id);
        if (frame.Next == info->Dependencies.size())
        {
            Order.push_back(frame.Id);
            visiting.erase(frame.Id);
            pending.pop_back();
            continue;
        }
        const auto& edge = info->Dependencies.at(frame.Next++);
        if (edge.Load != LoadPolicy::kHard)
        {
            continue;
        }
        const auto* child = source.FindProduct(edge.Id);
        if (child == nullptr || child->Kind != edge.Kind || visiting.contains(edge.Id))
        {
            report.Stage = LoadStage::kDependencies;
            report.Id = edge.Id;
            report.ExpectedKind = edge.Kind;
            report.ActualKind = child != nullptr ? child->Kind : "";
            if (child == nullptr)
            {
                return std::unexpected(MakeAssetError(AssetError::kUnknownProduct));
            }
            return std::unexpected(
                MakeAssetError(child->Kind != edge.Kind ? AssetError::kTypeMismatch : AssetError::kDependencyCycle));
        }
        if (Parent.emplace(edge.Id, frame.Id).second)
        {
            visiting.insert(edge.Id);
            pending.push_back({.Id = edge.Id});
        }
    }
    return {};
}

LoadReport LoadPlan::Describe(const RecordTable& source, LoadReport report) const
{
    auto id = report.Id;
    for (auto it = Parent.find(id); it != Parent.end(); it = Parent.find(id))
    {
        const auto* parent = source.FindProduct(it->second);
        LoadLocation location{.Parent = parent->Id, .Key = parent->Key.value_or(""), .Fields = {}};
        for (const auto& edge : parent->Dependencies)
        {
            if (edge.Id == id)
            {
                location.Fields.push_back(edge);
            }
        }
        report.Chain.push_back(std::move(location));
        id = it->second;
    }
    std::ranges::reverse(report.Chain);
    report.Chain.insert(report.Chain.begin(), Prefix.begin(), Prefix.end());
    return report;
}

LoadGraph::LoadGraph(RecordTable& records, std::unique_ptr<IoDispatcher> io)
    : Records(records)
    , Io(std::move(io))
{
}
LoadGraph::~LoadGraph() = default;
void LoadGraph::DrainSynchronously()
{
    Prune();
    Io.reset();
    for (const auto& attempt : Retiring)
    {
        PG_CHECK(attempt->Reap(true), "Cannot drain cancelled asset work");
    }
    Retiring.clear();
}

bool LoadGraph::MatchesFailureLocked(const LoadReport& failure) const
{
    const auto it = Failed.find(failure.Id);
    const auto* record = Records.Find(failure.Id);
    if (failure.RetryGate.lock() != Records.Gate || it == Failed.end() || record == nullptr ||
        record->Counts.State != RecordState::kFailed || record->Key.Generation != failure.Generation ||
        it->second.Original.Attempt != failure.Attempt || it->second.Original.Domain != failure.Domain ||
        it->second.Original.Batch != failure.Batch || it->second.Original.Stage != failure.Stage ||
        it->second.Original.Failure != failure.Failure || it->second.Original.ActualKind != failure.ActualKind ||
        it->second.Original.ExpectedKind != failure.ExpectedKind || it->second.Original.Revision != failure.Revision ||
        it->second.Original.Member != failure.Member ||
        failure.Batch != AssetSourceAccess::Batch(Records.SourceFor(failure.Id)).Value)
    {
        return false;
    }
    const auto* info = Records.FindProduct(failure.Requested.Id);
    if (info == nullptr || info->Kind != failure.Requested.Kind)
    {
        return false;
    }
    for (const auto& location : failure.Chain)
    {
        if (location.Parent != info->Id || location.Fields.empty())
        {
            return false;
        }
        const auto target = location.Fields.front().Id;
        if (!std::ranges::any_of(info->Dependencies,
                                 [&](const auto& edge) { return edge.Id == target && edge.Load == LoadPolicy::kHard; }))
        {
            return false;
        }
        info = Records.FindProduct(target);
        if (info == nullptr)
        {
            return false;
        }
    }
    return info->Id == failure.Id;
}

bool LoadGraph::EnqueueLocked(const std::shared_ptr<LoadRequest>& request, const LoadReport* retry)
{
    if (retry != nullptr)
    {
        if (!MatchesFailureLocked(*retry))
        {
            return false;
        }
        request->RetryAttempt = retry->Attempt;
        // 先恢复报告指定的产品及其前置，成功后再检查入口的其他依赖。
        request->Report.Id = retry->Id;
        request->Report.ExpectedKind = retry->ExpectedKind;
        request->Report.Chain = retry->Chain;
    }
    Pending.push_back(request);
    return true;
}

void LoadGraph::AdmitPendingLocked()
{
    std::erase_if(
        Pending,
        [&](const auto& request)
        {
            // 同步接管只接纳与目标链共享产品的等待者，其他命中和错误留给常规推进点。
            if (SyncPlan != nullptr && !SyncPlan->Contains(request->Report.Id))
            {
                const auto& source = Records;
                const auto* product = source.FindProduct(request->Report.Id);
                LoadPlan candidate;
                candidate.Request = request;
                if (product == nullptr || product->Kind != request->Report.ExpectedKind || !candidate.Build(source) ||
                    !std::ranges::any_of(candidate.Order, [&](auto id) { return SyncPlan->Contains(id); }))
                {
                    return false;
                }
            }
            if (request->Waiting())
            {
                Admit(request);
            }
            else if (request->LastSubmission > request->Serial && !Active.empty())
            {
                // 已撤销的中间请求仍可证明相邻提交之间没有空档。只保留有效路径，不取得任何持有。
                const auto& source = Records;
                const auto* product = source.FindProduct(request->Report.Id);
                LoadPlan relay;
                relay.Request = request;
                if (product != nullptr && product->Kind == request->Report.ExpectedKind && relay.Build(source))
                {
                    Plans.emplace(request->Serial, std::move(relay));
                }
            }
            return true;
        });
}

void LoadGraph::ResumeRootsLocked()
{
    for (auto it = Plans.begin(); it != Plans.end();)
    {
        const auto request = it->second.Request;
        ++it;
        auto& report = request->Report;
        if (!request->Waiting() || request->RetryAttempt == 0 || report.Requested.Id == report.Id)
        {
            continue;
        }
        const auto* target = Records.Find(report.Id);
        if (target == nullptr || !target->Current)
        {
            continue;
        }
        // 去掉本阶段的临时持有，再在同一把门锁下接纳原入口。其他故障仍需各自的显式重试。
        Plans.erase(request->Serial);
        request->DropLocked();
        request->RetryAttempt = 0;
        LoadReport root;
        root.Requested = std::move(report.Requested);
        root.Id = root.Requested.Id;
        root.ExpectedKind = root.Requested.Kind;
        root.Domain = report.Domain;
        root.Batch = report.Batch;
        report = std::move(root);
        Admit(request);
    }
}

void LoadGraph::Admit(const std::shared_ptr<LoadRequest>& request)
{
    auto& report = request->Report;
    report.Stage = LoadStage::kResolve;
    const auto& source = Records;
    report.Batch = AssetSourceAccess::Batch(Records.SourceFor(report.Id)).Value;
    const auto* root = source.FindProduct(report.Id);
    const auto* external = Records.Config.Source.FindExternal(report.Id);
    if (root != nullptr)
    {
        report.ActualKind = root->Kind;
    }
    else if (external != nullptr)
    {
        report.ActualKind = external->Kind;
    }
    if (root == nullptr || report.ActualKind != report.ExpectedKind)
    {
        auto missing = external != nullptr ? AssetError::kNotInstalled : AssetError::kUnknownProduct;
        if (Records.Rejected.contains(report.Id))
        {
            missing = AssetError::kNotAdmitted;
        }
        report.Failure = MakeAssetError(root != nullptr ? AssetError::kTypeMismatch : missing);
        request->FinishLocked(report);
        return;
    }
    LoadPlan plan;
    plan.Request = request;
    plan.Prefix = std::move(report.Chain);
    if (request->RetryAttempt != 0)
    {
        const auto cached = Failed.find(report.Id);
        const auto* record = Records.Find(report.Id);
        if (cached == Failed.end() || cached->second.Original.Attempt != request->RetryAttempt || record == nullptr ||
            record->Counts.State != RecordState::kFailed ||
            record->Key.Generation != cached->second.Original.Generation ||
            record->PendingAttempt != request->RetryAttempt)
        {
            report.Failure = MakeAssetError(AssetError::kInvalidHandle);
            request->FinishLocked(plan.Describe(source, report));
            return;
        }
    }
    if (auto status = plan.Build(source); !status)
    {
        report.Failure = status.error();
        request->FinishLocked(plan.Describe(source, report));
        return;
    }
    for (const auto id : plan.Order)
    {
        auto* record = Records.Find(id);
        if (const auto failed = Failed.find(id); failed != Failed.end())
        {
            if (record != nullptr && record->Counts.State == RecordState::kFailed &&
                record->Key.Generation == failed->second.Original.Generation &&
                failed->second.Original.Batch == AssetSourceAccess::Batch(Records.SourceFor(id)).Value &&
                record->PendingAttempt == failed->second.Original.Attempt)
            {
                if (request->RetryAttempt == failed->second.Original.Attempt)
                {
                    continue;
                }
                FinishFailureLocked(*request, plan.Describe(source, failed->second.Original));
                return;
            }
            Failed.erase(failed);
        }
        if (record == nullptr || !record->Current)
        {
            continue;
        }
        if (id == root->Id)
        {
            report.Generation = record->Key.Generation;
            report.Revision = record->Counts.Revision;
            report.Attempt = record->Attempt;
            report.Stage = LoadStage::kReady;
            report.Fields = root->Dependencies;
            report.Member = AssetSourceAccess::Member(Records.SourceFor(id), id);
            Records.Touch(*record);
            request->FinishLocked(report, record);
            return;
        }
        if (record->Counts.Requests == kMax)
        {
            report.Failure = MakeAssetError(AssetError::kCapacityExhausted);
            request->FinishLocked(report);
            return;
        }
        ++record->Counts.Requests;
        request->Held.push_back(record);
    }
    Plans.emplace(request->Serial, std::move(plan));
}

void LoadGraph::FinishFailureLocked(LoadRequest& request, LoadReport report)
{
    const auto cached = Failed.find(report.Id);
    if (cached != Failed.end() && cached->second.Original.Attempt == report.Attempt)
    {
        report.Requested = request.Report.Requested;
        cached->second.Paths.insert_or_assign(report.Requested.Id, report);
    }
    request.FinishLocked(std::move(report));
}

void LoadGraph::Fail(const Waiters& waiting, const LoadReport& report)
{
    const std::scoped_lock lock(Records.Gate->Mutex);
    for (const auto& entry : waiting)
    {
        if (entry->Waiting())
        {
            const auto& plan = Plans.at(entry->Serial);
            auto result = plan.Describe(Records, report);
            if (report.Failure == MakeAssetError(AssetError::kLimitExceeded) ||
                report.Failure == MakeAssetError(AssetError::kCapacityExhausted))
            {
                // 同一失败成员可由不同入口请求。撤销其他成员前按各自的 Hard 计划记录重试需求。
                for (const auto id : plan.Order)
                {
                    const auto* record = Records.Find(id);
                    if (id == report.Id || (record != nullptr && record->Current))
                    {
                        continue;
                    }
                    const auto found = Active.find(id);
                    const auto bytes = found == Active.end() ? 0 : found->second->ColdBytes;
                    result.ColdPeers.push_back({.Id = id, .Bytes = bytes});
                }
            }
            FinishFailureLocked(*entry, std::move(result));
        }
    }
}

void LoadGraph::Progress(ProductId id, Waiters waiting)
{
    auto it = Active.find(id);
    const bool starting = it == Active.end();
    task::Priority priority = task::Priority::kBackground;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        std::erase_if(waiting, [](const auto& entry) { return !entry->Waiting(); });
        if (waiting.empty())
        {
            return;
        }
        for (const auto& entry : waiting)
        {
            priority = std::min(priority, entry->Priority);
        }
    }
    if (starting)
    {
        if (Sequence == kMax)
        {
            auto report = waiting.front()->Report;
            report.Failure = MakeAssetError(AssetError::kCapacityExhausted);
            Fail(waiting, report);
            return;
        }
        it = Active.emplace(id, std::make_unique<LoadAttempt>(*this, id, ++Sequence)).first;
        it->second->Observed = waiting.back()->Serial;
        it->second->Demand = std::move(waiting);
    }
    auto& attempt = *it->second;
    attempt.SetPriority(priority);
    const auto status = starting ? attempt.Start() : attempt.Advance();
    auto& report = attempt.Report;
    if (!status)
    {
        report.Failure = status.error();
        {
            const std::scoped_lock lock(Records.Gate->Mutex);
            auto* record = Records.Find(attempt.Token);
            if (record != nullptr && attempt.ValidLocked(*record) && Cacheable(report))
            {
                record->Counts.State = RecordState::kFailed;
                report.RetryGate = Records.Gate;
                Failed.insert_or_assign(id, CachedFailure{.Original = report, .Paths = {}});
            }
            else if (record != nullptr && !record->Current && record->PendingAttempt == report.Attempt)
            {
                record->Counts.State = RecordState::kUnloaded;
            }
        }
        if (SyncPlan != nullptr && status.error() == MakeAssetError(AssetError::kCapacityExhausted))
        {
            Fail({SyncPlan->Request}, report);
        }
        else
        {
            Fail(attempt.Demand, report);
        }
    }
    attempt.ProtectDelivery();
    if (!status || report.Stage == LoadStage::kReady)
    {
        if (SyncPlan != nullptr)
        {
            RestorePriority(attempt);
        }
        Active.erase(it);
        return;
    }
    const std::scoped_lock lock(Records.Gate->Mutex);
    for (const auto& entry : attempt.Demand)
    {
        if (entry->Waiting() && entry->Report.Id == id)
        {
            auto requested = std::move(entry->Report.Requested);
            entry->Report = report;
            entry->Report.Requested = std::move(requested);
        }
    }
}

void LoadGraph::InvalidateLocked(const std::set<ProductId>& ids)
{
    // 首次读取只替换装配路径。保持原请求、优先级、交付组与取消状态，旧尝试不得接管新需求。
    for (const auto id : ids)
    {
        if (const auto active = Active.find(id); active != Active.end())
        {
            active->second->Demand.clear();
        }
        Failed.erase(id);
        auto* record = Records.Find(id);
        if (record != nullptr && record->Counts.State == RecordState::kFailed)
        {
            record->Counts.State = RecordState::kUnloaded;
        }
    }
    std::erase_if(Plans,
                  [&](const auto& entry)
                  {
                      const auto& plan = entry.second;
                      if (!std::ranges::any_of(plan.Order, [&](auto id) { return ids.contains(id); }))
                      {
                          return false;
                      }
                      if (plan.Request->Waiting())
                      {
                          plan.Request->DropLocked();
                          Pending.push_back(plan.Request);
                      }
                      return true;
                  });
    for (const auto& request : Pending)
    {
        auto& report = request->Report;
        if (request->Waiting() && (ids.contains(report.Id) || ids.contains(report.Requested.Id)))
        {
            LoadReport root;
            root.Requested = std::move(report.Requested);
            root.Domain = report.Domain;
            root.Id = root.Requested.Id;
            root.ExpectedKind = root.Requested.Kind;
            report = std::move(root);
            request->RetryAttempt = 0;
        }
    }
}

void LoadGraph::Prune()
{
    for (auto it = Active.begin(); it != Active.end();)
    {
        if (SyncPlan != nullptr && !SyncPlan->Contains(it->first))
        {
            ++it;
            continue;
        }
        std::unique_ptr<LoadAttempt> attempt;
        auto priority = task::Priority::kBackground;
        {
            const std::scoped_lock lock(Records.Gate->Mutex);
            if (it->second->NeededLocked())
            {
                for (const auto& entry : it->second->Demand)
                {
                    priority = std::min(priority, entry->Priority);
                }
            }
            else
            {
                // 在最后需求判定点移出合并表，解锁后才停止底层工作和销毁捕获。
                attempt = std::move(it->second);
                it = Active.erase(it);
            }
        }
        if (!attempt)
        {
            it->second->SetPriority(priority);
            ++it;
            continue;
        }
        if (SyncPlan != nullptr)
        {
            RestorePriority(*attempt);
        }
        attempt->Cancel();
        if (!attempt->Reap(false))
        {
            Retiring.push_back(std::move(attempt));
        }
    }
    if (SyncPlan == nullptr)
    {
        std::erase_if(Retiring, [](auto& attempt) { return attempt->Reap(false); });
    }
}

Status LoadGraph::Advance(std::span<const std::shared_ptr<LoadRequest>> requests)
{
    std::map<ProductId, Waiters> demands;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        for (const auto& request : requests)
        {
            if (request->Active && request->Cancelling && !request->Complete)
            {
                request->Report.Stage = LoadStage::kCancelled;
                request->Report.Failure = MakeAssetError(AssetError::kCancelled);
                request->FinishLocked(request->Report);
            }
        }
        AdmitPendingLocked();
        // 所有旧尝试先观察已退出的中间请求，再清除失效计划。
        for (const auto& [_, attempt] : Active)
        {
            (void)attempt->NeededLocked();
        }
        std::erase_if(Plans, [](const auto& item) { return !item.second.Request->Waiting(); });
        ResumeRootsLocked();
        for (const auto& [_, plan] : Plans)
        {
            for (const auto id : plan.Order)
            {
                const auto* record = Records.Find(id);
                if (record == nullptr || !record->Current)
                {
                    demands[id].push_back(plan.Request);
                }
            }
        }
        // 恢复的入口沿用原请求号。仅与仍有连续需求的在途尝试合并。
        for (const auto& [id, attempt] : Active)
        {
            const auto it = demands.find(id);
            if (!attempt->Demand.empty() && it != demands.end())
            {
                attempt->Demand = it->second;
            }
        }
    }
    Prune();
    if (auto result = Io->PumpCompletions(Active.size()); !result)
    {
        return std::unexpected(result.error());
    }
    for (auto& [id, demand] : demands)
    {
        Progress(id, std::move(demand));
    }
    Prune();
    return Records.Collect();
}
} // namespace pg::asset::detail
