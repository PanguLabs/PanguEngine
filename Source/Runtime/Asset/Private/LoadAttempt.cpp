#include "LoadAttempt.h"
#include "AssetSourceAccess.h"
#include "IoDispatcher.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <Check.h>
#include <Result.h>
#include <TaskError.h>
#include <TaskScheduler.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <stop_token>
#include <utility>

namespace pg::asset::detail
{
LoadAttempt::LoadAttempt(LoadGraph& graph, ProductId id, std::uint64_t sequence)
    : Graph(graph)
    , Records(graph.Records)
    , Io(*graph.Io)
    , Source(Records.SourceFor(id))
    , Product(*Source.FindProduct(id))
    , Scheduler(Records.Config.Scheduler)
{
    Report.Domain = Records.Config.Domain;
    Report.Id = id;
    Report.Batch = AssetSourceAccess::Batch(Source).Value;
    Report.Attempt = sequence;
    Report.ExpectedKind = Product.Kind;
    Report.ActualKind = Product.Kind;
    Report.Fields = Product.Dependencies;
    Report.Member = AssetSourceAccess::Member(Source, id);
}

Status LoadAttempt::Start()
{
    Report.Stage = LoadStage::kResolve;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        // 最后一个重试请求在启动前撤销时，原故障仍可供后续请求查询与重试。
        if (!NeededLocked())
        {
            return std::unexpected(MakeAssetError(AssetError::kCancelled));
        }
        const auto failure = Graph.Failed.find(Product.Id);
        if (failure != Graph.Failed.end() &&
            !std::ranges::any_of(Demand, [&](const auto& entry)
                                 { return entry->RetryAttempt == failure->second.Original.Attempt; }))
        {
            Report = failure->second.Original;
            return std::unexpected(Report.Failure.value_or(MakeAssetError(AssetError::kInvalidHandle)));
        }
        auto key = Records.BeginLocked(Product.Id);
        if (!key)
        {
            return std::unexpected(key.error());
        }
        Token = *key;
        Report.Generation = Token.Generation;
        if (failure != Graph.Failed.end())
        {
            Graph.Failed.erase(failure);
        }
        auto& record = *Records.Find(Token);
        record.PendingAttempt = Report.Attempt;
        record.Counts.EffectivePriority = Priority;
        Report.Revision = record.Counts.Revision;
    }
    Report.Stage = LoadStage::kLoader;
    auto lease = Records.Config.Loaders->Resolve(Product);
    if (!lease)
    {
        return std::unexpected(lease.error());
    }
    Loader = std::make_shared<LoaderLease>(std::move(*lease));
    auto estimate = Loader->Estimate(Product);
    if (!estimate)
    {
        return std::unexpected(estimate.error());
    }
    const ChunkId chunk{.Owner = Product.Id};
    const auto* info = Source.FindChunk(chunk);
    if (info == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kUnknownChunk));
    }
    Report.Stage = LoadStage::kBudget;
    auto reserved = Records.Budget().Reserve({
        .Token = Token,
        .ResidentBytes = estimate->ResidentBytes,
        .ScratchBytes = estimate->ScratchBytes,
        .BlockBytes = info->Size,
        .Provider = Loader->Owner(),
    });
    if (!reserved)
    {
        return std::unexpected(reserved.error());
    }
    // 已通过账本的逐项溢出检查。块额度移交给 IO 后，重试仍要从完整预留开始。
    ColdBytes = estimate->ResidentBytes + estimate->ScratchBytes + info->Size;
    Budget = std::move(*reserved);
    Report.Stage = LoadStage::kRead;
    auto read = Io.Request(
        Source, chunk, Priority,
        [this](Result<BlockLease> result) noexcept
        {
            Block.emplace(std::move(result));
            Read.reset();
        },
        Budget.get());
    if (!read)
    {
        return std::unexpected(read.error());
    }
    Read.emplace(std::move(*read));
    return {};
}

void LoadAttempt::ProtectDelivery() const
{
    if (!Loader)
    {
        return;
    }
    for (const auto& entry : Demand)
    {
        if (entry->Group == nullptr || !entry->Group->Notice)
        {
            continue;
        }
        auto& leases = entry->Group->Notice->Leases;
        if (std::ranges::find(leases, Loader) == leases.end())
        {
            leases.push_back(Loader);
        }
    }
}

bool LoadAttempt::NeededLocked()
{
    Graph.AdmitPendingLocked();
    // 宿主可能在本轮处理其他产品时接纳了新请求。发布或解绑前按提交序号补齐本产品的直接和间接需求。
    for (auto it = Graph.Plans.upper_bound(Observed); it != Graph.Plans.end(); ++it)
    {
        const auto& plan = it->second;
        const auto& request = plan.Request;
        if (!plan.Contains(Product.Id))
        {
            continue;
        }
        // 最后一路退出后提交的请求不能使旧尝试重新生效。
        if (std::ranges::any_of(Demand, [&](const auto& entry)
                                { return entry->Waiting() || entry->LastSubmission >= request->Serial; }))
        {
            Demand.push_back(request);
        }
    }
    Observed = Records.Gate->Submitted;
    std::erase_if(Demand, [](const auto& entry) { return !entry->Waiting(); });
    return !Demand.empty();
}

bool LoadAttempt::ValidLocked(const Record& record)
{
    return record.PendingAttempt == Report.Attempt && record.Counts.Revision == Report.Revision &&
           Report.Batch == AssetSourceAccess::Batch(Records.SourceFor(Product.Id)).Value && NeededLocked();
}

void LoadAttempt::PublishLocked(Record& record)
{
    Report.Stage = LoadStage::kReady;
    Report.Revision = record.Counts.Revision;
    for (const auto& entry : Demand)
    {
        if (!entry->Waiting())
        {
            continue;
        }
        if (entry->Report.Requested.Id == Product.Id)
        {
            entry->FinishLocked(Report, &record);
        }
        else if (record.Counts.Requests == std::numeric_limits<std::uint64_t>::max())
        {
            auto failed = Report;
            failed.Failure = MakeAssetError(AssetError::kCapacityExhausted);
            entry->FinishLocked(std::move(failed));
        }
        else
        {
            ++record.Counts.Requests;
            entry->Held.push_back(&record);
        }
    }
}

void LoadAttempt::SetPriority(task::Priority priority)
{
    if (Priority == priority)
    {
        return;
    }
    Priority = priority;
    if (Token.Generation != 0)
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        if (auto* record = Records.Find(Token))
        {
            record->Counts.EffectivePriority = priority;
        }
    }
    if (Read)
    {
        PG_CHECK(Io.Reprioritize(*Read, priority), "Invalid asset read");
    }
    if (Task)
    {
        const auto status = Scheduler.SetPriority(Task->Ticket(), priority);
        PG_CHECK(status || status.error() == task::MakeTaskError(task::TaskError::kInvalidHandle),
                 "Invalid asset task");
    }
}

Status LoadAttempt::Advance()
{
    if (Read)
    {
        return {};
    }
    if (!Task && Block)
    {
        if (!*Block)
        {
            return std::unexpected(Block->error());
        }
        Report.Stage = LoadStage::kDecode;
        auto scheduled = Scheduler.Submit({
            .Work = [this](std::stop_token stop) noexcept -> Status
            {
                Decoded.emplace(Loader->Decode(Product, std::move(**Block), std::move(stop), Budget.get()));
                if (!*Decoded)
                {
                    return std::unexpected(Decoded->error());
                }
                return {};
            },
            .Priority = Priority,
        });
        if (!scheduled)
        {
            if (scheduled.error() == task::MakeTaskError(task::TaskError::kCapacityExhausted))
            {
                return {};
            }
            return std::unexpected(scheduled.error());
        }
        Task.emplace(std::move(*scheduled));
        return {};
    }
    if (!Reap(false))
    {
        return {};
    }
    if (!Decoded)
    {
        return std::unexpected(MakeAssetError(AssetError::kCancelled));
    }
    auto& decoded = *Decoded;
    if (!decoded)
    {
        return std::unexpected(decoded.error());
    }
    Report.Stage = LoadStage::kDependencies;
    {
        const std::scoped_lock lock(Records.Gate->Mutex);
        for (const auto& edge : Product.Dependencies)
        {
            if (edge.Load == LoadPolicy::kHard)
            {
                const auto* child = Records.Find(edge.Id);
                if (child == nullptr || !child->Current)
                {
                    return {};
                }
            }
        }
        if (!NeededLocked())
        {
            return std::unexpected(MakeAssetError(AssetError::kCancelled));
        }
    }
    auto children = Records.Capture(Token);
    if (!children)
    {
        return std::unexpected(children.error());
    }
    Report.Stage = LoadStage::kFinalize;
    auto value = Loader->Finalize(std::move(*decoded), children->View(), Budget.get());
    if (!value)
    {
        return std::unexpected(value.error());
    }
    if (!Loader->Instance()->BindsPayloads())
    {
        children->KeepIdentities();
    }
    Report.Stage = LoadStage::kCommit;
    return Records.Commit(Token, std::move(*value), std::move(*children), std::move(Budget), this);
}

void LoadAttempt::Cancel()
{
    if (Read)
    {
        PG_CHECK(Io.Cancel(*Read), "Invalid pending read");
    }
    if (Task)
    {
        PG_CHECK(Task->Cancel(), "Invalid pending decode");
    }
    Records.Budget().Abandon(Budget);
    if (Read)
    {
        // 物理读取和校验可能仍在执行。保留 Loader 保护，块额度由底层存储持有。
        Budget.reset();
    }
}

bool LoadAttempt::Reap(bool drain)
{
    if (!Task)
    {
        return !Read || Read->Expired();
    }
    const auto state = Task->Inspect();
    if (state == task::TaskState::kQueued || state == task::TaskState::kRunning)
    {
        if (!drain)
        {
            return false;
        }
        PG_CHECK(Scheduler.Wait(Task->Ticket(), std::chrono::steady_clock::time_point::max()), "Cannot drain decode");
    }
    const auto status = Scheduler.ReleaseCompletion(Task->Ticket());
    PG_CHECK(status || status.error() == task::MakeTaskError(task::TaskError::kInvalidHandle), "Cannot release decode");
    Task.reset();
    Block.reset();
    return true;
}
} // namespace pg::asset::detail
