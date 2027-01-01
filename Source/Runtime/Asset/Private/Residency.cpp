#include "Residency.h"
#include "BudgetLedger.h"
#include "Payload.h"
#include "RecordTable.h"
#include "RequestTable.h"
#include <AssetBudget.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <Result.h>
#include <algorithm>
#include <cstdint>
#include <expected>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace pg::asset::detail
{
namespace
{
std::string Category(const std::string& kind, const BudgetLimits& limits)
{
    if (kind == "Texture" || kind == "Mesh" || kind == "Audio" || kind == "Animation" || limits.Soft.contains(kind))
    {
        return kind;
    }
    return "Others";
}

bool Available(const Record& record)
{
    return record.Current && !record.InFlight && record.Counts.External == 0 && record.Counts.Requests == 0 &&
           record.Current->Borrows == 0;
}
} // namespace

Residency::Residency(const RecordTable& table, bool inspect)
    : Stats(table.Ledger.State->Stats)
{
    // 记录的总依赖数还包含指向旧版本的具体父边。快照按实际被引用的版本归属。
    const auto children = [inspect](const PayloadVersion* version)
    {
        std::vector<ProductId> result;
        if (inspect && version != nullptr)
        {
            for (const auto& child : version->Children.Identities)
            {
                result.push_back(child->Key.Id);
            }
            for (const auto& child : version->Children.Pins)
            {
                result.push_back(child->Id);
            }
        }
        return result;
    };
    std::map<const Record*, std::uint64_t> oldParents;
    for (const auto& retired : table.Retired)
    {
        if (retired->Parents != 0)
        {
            oldParents[retired->Owner] += retired->Parents;
        }
    }
    for (const auto& [id, slot] : table.Index)
    {
        auto& record = *table.Slots.at(slot);
        const auto counts = record.Inspect();
        const auto bytes = record.Current ? record.Current->Value.Size() : 0;
        const auto borrows = record.Current ? record.Current->Borrows : 0;
        const auto old = oldParents.find(&record);
        Stats.Holders.push_back({
            .Id = id,
            .Bytes = bytes,
            .External = counts.External,
            .Requests = counts.Requests,
            .Dependencies = counts.Dependencies - (old == oldParents.end() ? 0 : old->second),
            .Borrows = borrows,
            .InFlight = record.InFlight,
            .State = counts.State,
            .Generation = counts.Generation,
            .Revision = counts.Revision,
            .Children = children(record.Current.get()),
        });
        Accumulate(Stats.External, counts.External);
        Accumulate(Stats.Requests, counts.Requests);
        Accumulate(Stats.Dependencies, counts.Dependencies);
        Accumulate(Stats.Borrows, borrows);
        if (record.InFlight)
        {
            Accumulate(Stats.InFlight);
        }
        Stats.Categories[Category(record.Kind, table.Config.Limits)] += bytes;
        switch (counts.State)
        {
        case RecordState::kLoading:
            Accumulate(Stats.Loading);
            break;
        case RecordState::kReady:
            Accumulate(Stats.Ready);
            break;
        case RecordState::kIdle:
            Accumulate(Stats.Idle);
            if (Available(record))
            {
                Roots.push_back(&record);
            }
            break;
        case RecordState::kFailed:
            Accumulate(Stats.Failed);
            break;
        default:
            break;
        }
    }
    for (const auto& retired : table.Retired)
    {
        const auto bytes = retired->Value.Size();
        Stats.Holders.push_back({
            .Id = retired->Id,
            .Bytes = bytes,
            .Dependencies = retired->Parents,
            .Borrows = retired->Borrows,
            .Retired = true,
            .State = RecordState::kRetiring,
            .Children = children(retired.get()),
        });
        Stats.Categories[Category(retired->Kind, table.Config.Limits)] += bytes;
        Accumulate(Stats.Retiring);
        Accumulate(Stats.Borrows, retired->Borrows);
        Stats.RetiredBytes += retired->Value.Size();
    }
    Stats.IdleBytes = Reclaimable(Roots);
}

std::uint64_t Residency::Reclaimable(const std::vector<Record*>& roots)
{
    std::uint64_t bytes{};
    std::map<Record*, std::uint64_t> released;
    std::map<const PayloadVersion*, std::uint64_t> oldParents;
    std::vector<const PayloadVersion*> pending;
    pending.reserve(roots.size());
    for (const auto* root : roots)
    {
        pending.push_back(root->Current.get());
    }
    while (!pending.empty())
    {
        const auto* version = pending.back();
        pending.pop_back();
        if (version == version->Owner->Current.get())
        {
            bytes += version->Value.Size();
        }
        for (const auto& child : version->Children.Identities)
        {
            if (++released[child.get()] == child->Counts.Dependencies && Available(*child))
            {
                pending.push_back(child->Current.get());
            }
        }
        for (const auto& child : version->Children.Pins)
        {
            auto* owner = child->Owner;
            // 旧父指向的具体子版本也可能已退役。仍有借用或其他父持有时，不沿此边推断更多收益。
            if (child.get() != owner->Current.get() && child->Borrows == 0 &&
                ++oldParents[child.get()] == child->Parents)
            {
                pending.push_back(child.get());
            }
            if (++released[owner] == owner->Counts.Dependencies && Available(*owner))
            {
                pending.push_back(owner->Current.get());
            }
        }
    }
    return bytes;
}

Record* Residency::Candidate(const BudgetLimits& limits) const
{
    const auto rank = [&](Record* record)
    {
        const auto category = Category(record->Kind, limits);
        const auto soft = limits.Soft.find(category);
        const bool over = soft != limits.Soft.end() && Stats.Categories.at(category) > soft->second;
        return std::tuple{!over, record->LastUse, Stats.IdleBytes - Reclaimable({record}), record->Key.Id};
    };
    return Roots.empty() ? nullptr : *std::ranges::min_element(Roots, {}, rank);
}

AssetStats RecordTable::Inspect() const
{
    const std::scoped_lock lock(Gate->Mutex);
    return Residency(*this, true).Stats;
}

AssetStats RequestTable::Inspect() const
{
    const std::scoped_lock lock(Records.Gate->Mutex);
    auto stats = Residency(Records, true).Stats;
    for (const auto& [id, cached] : Graph.Failed)
    {
        const auto& report = cached.Original;
        const auto* record = Records.Find(id);
        if (record != nullptr && record->Counts.State == RecordState::kFailed &&
            record->Key.Generation == report.Generation && record->PendingAttempt == report.Attempt)
        {
            const auto previous = stats.Failures.size();
            for (const auto& [_, path] : cached.Paths)
            {
                if (Graph.MatchesFailureLocked(path))
                {
                    stats.Failures.push_back(path);
                }
            }
            if (stats.Failures.size() == previous)
            {
                stats.Failures.push_back(report);
            }
        }
    }
    return stats;
}

Result<std::uint64_t> RecordTable::TrimIdle(std::uint64_t target)
{
    if (auto host = CheckHost(); !host)
    {
        return std::unexpected(host.error());
    }
    std::uint64_t released{};
    // Worker 归还借用只扣计数。即使没有闲置记录，也须先清理可销毁的退役版本。
    if (auto result = Collect(&released); !result)
    {
        return std::unexpected(result.error());
    }
    for (;;)
    {
        {
            const std::scoped_lock lock(Gate->Mutex);
            const Residency residency(*this);
            if (residency.Stats.IdleBytes <= target && target != 0)
            {
                return released;
            }
            auto* victim = residency.Candidate(Config.Limits);
            if (victim == nullptr)
            {
                return released;
            }
            Accumulate(Ledger.State->Stats.Evictions);
            RetireLocked(*victim);
        }
        // 释放父对象可重入管理器，下一轮重新核对弱提升和子持有。
        if (auto result = Collect(&released); !result)
        {
            return std::unexpected(result.error());
        }
    }
}
} // namespace pg::asset::detail
