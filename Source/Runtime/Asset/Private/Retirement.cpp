#include "Retirement.h"
#include "LoaderRegistry.h"
#include "Payload.h"
#include "RecordTable.h"
#include <AssetIdentityTypes.h>
#include <AssetManager.h>
#include <AssetSource.h>
#include <Check.h>
#include <ModuleIdentity.h>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>
namespace pg::asset::detail
{
std::uint64_t UpdateBudget::ReclaimableLocked(const RecordTable& records) const
{
    std::map<const PayloadVersion*, std::uint64_t> held;
    std::vector<const PayloadVersion*> ready;
    for (const auto& token : Replacing)
    {
        const auto* record = records.Find(token);
        if (record == nullptr || !record->Current || record->Current->Borrows != 0)
        {
            continue;
        }
        const auto* current = record->Current.get();
        held.emplace(current, current->Parents);
        if (current->Parents == 0)
        {
            ready.push_back(current);
        }
    }
    std::uint64_t bytes{};
    while (!ready.empty())
    {
        const auto* version = ready.back();
        ready.pop_back();
        bytes += version->Value.Size();
        for (const auto& pin : version->Children.Pins)
        {
            // 只有全部具体父版本均可回收时，才把同组子项计入释放额。
            const auto it = held.find(pin.get());
            if (it != held.end() && --it->second == 0)
            {
                ready.push_back(pin.get());
            }
        }
    }
    return bytes;
}

namespace
{
template <class T>
std::set<T> Ancestors(const std::map<T, std::vector<T>>& parents, std::vector<T> pending)
{
    std::set<T> affected;
    while (!pending.empty())
    {
        const auto id = pending.back();
        pending.pop_back();
        if (affected.insert(id).second)
        {
            const auto it = parents.find(id);
            if (it != parents.end())
            {
                pending.append_range(it->second);
            }
        }
    }
    return affected;
}
} // namespace

std::set<ProductId> RecordTable::BlockLoaderLocked(module::ModuleId provider)
{
    // 目录的反向 Hard 闭包同时覆盖尚未接纳的请求和只持有子身份的已装配父项。
    std::map<ProductId, std::vector<ProductId>> parents;
    std::vector<ProductId> pending;
    for (const auto& [id, source] : Sources)
    {
        const auto& product = *source.FindProduct(id);
        if (Config.Loaders->ProviderOf(product) == provider)
        {
            pending.push_back(id);
        }
        for (const auto& edge : product.Dependencies)
        {
            if (edge.Load == LoadPolicy::kHard)
            {
                parents[edge.Id].push_back(id);
            }
        }
    }
    auto affected = Ancestors(parents, std::move(pending));
    Blocked.insert(affected.begin(), affected.end());
    return affected;
}

namespace
{
void ReportVersion(DrainReport& report, const PayloadVersion& version, const RecordSnapshot& counts)
{
    const auto add = [&](DrainHolder holder, std::uint64_t count)
    {
        if (count != 0)
        {
            report.Blockers.push_back({
                .Id = version.Id,
                .Provider = version.Provider,
                .Holder = holder,
                .Count = count,
                .Bytes = version.Value.Size(),
            });
        }
    };
    add(DrainHolder::kExternal, counts.External);
    add(DrainHolder::kRequest, counts.Requests);
    add(DrainHolder::kDependency, counts.Dependencies);
    add(DrainHolder::kBorrow, version.Borrows);
    if (counts.External == 0 && counts.Requests == 0 && counts.Dependencies == 0 && version.Borrows == 0)
    {
        // Worker 在本轮 Collect 后刚归还，仍须等待宿主析构。
        add(DrainHolder::kRetiring, 1);
    }
}
} // namespace

void RecordTable::DrainRecords(const std::set<ProductId>* affected, module::ModuleId provider, DrainReport& report)
{
    const auto selected = [&](ProductId id) { return affected == nullptr || affected->contains(id); };
    for (;;)
    {
        PG_CHECK(Collect(), "Only the host may drain assets");
        const std::scoped_lock lock(Gate->Mutex);
        bool retired{};
        for (auto it = Index.begin(); it != Index.end();)
        {
            auto& record = *Slots.at((it++)->second);
            const auto& counts = record.Counts;
            if (selected(record.Key.Id) && !record.InFlight && counts.External == 0 && counts.Requests == 0 &&
                counts.Dependencies == 0)
            {
                RetireLocked(record);
                retired = true;
            }
        }
        if (retired)
        {
            continue;
        }
        // Record 的依赖计数同时包括身份和各代具体版本。旧版本的父边单独列出。
        std::map<const Record*, std::uint64_t> oldParents;
        std::set<const PayloadVersion*> retained;
        if (affected != nullptr)
        {
            // 更新可能已移除这条 Hard 边。沿具体旧父版本回溯，报告真正阻塞卸载的借用。
            std::map<const PayloadVersion*, std::vector<const PayloadVersion*>> parents;
            std::vector<const PayloadVersion*> pending;
            for (const auto& version : Retired)
            {
                for (const auto& child : version->Children.Pins)
                {
                    parents[child.get()].push_back(version.get());
                    if (child->Provider == provider || selected(child->Id))
                    {
                        pending.push_back(child.get());
                    }
                }
            }
            retained = Ancestors(parents, std::move(pending));
        }
        for (const auto& version : Retired)
        {
            oldParents[version->Owner] += version->Parents;
            if (selected(version->Id) || version->Provider == provider || retained.contains(version.get()))
            {
                ReportVersion(report, *version, {.Dependencies = version->Parents});
            }
        }
        for (const auto& [id, slot] : Index)
        {
            const auto& record = *Slots.at(slot);
            if (selected(id) && record.Current)
            {
                auto counts = record.Counts;
                counts.Dependencies -= oldParents[&record];
                ReportVersion(report, *record.Current, counts);
            }
        }
        for (const auto& [_, block] : Ledger.State->Blocks)
        {
            if (selected(block.Id) || block.Provider == provider)
            {
                report.Blockers.push_back(block);
            }
        }
        return;
    }
}
} // namespace pg::asset::detail
