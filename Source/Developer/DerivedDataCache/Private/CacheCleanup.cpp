#include "DerivedDataCache.h"

#include "CacheLocks.h"
#include "DerivedDataKey.h"
#include "RecordStore.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pg::ddc
{
namespace
{
using detail::CacheArea;
using detail::CacheFile;
using detail::LockMode;
using detail::RecordStore;
using References = std::unordered_set<std::string>;

struct Inventory
{
    std::vector<CacheFile> Records;
    std::vector<CacheFile> Objects;
    std::uint64_t Bytes{};
    std::uint64_t AllocatedBytes{};
};

std::uint64_t TotalBytes(const std::vector<CacheFile>& files, std::uint64_t CacheFile::* const field = &CacheFile::Size)
{
    std::uint64_t total = 0;
    for (const auto& file : files)
    {
        total += file.*field;
    }
    return total;
}

void KeepDigests(std::vector<CacheFile>& files)
{
    std::erase_if(files, [](const CacheFile& file) { return !detail::DigestName(file.Name); });
}

Result<Inventory> Inspect(const RecordStore& store, const bool measureAllocated = false)
{
    auto records = store.Files(CacheArea::kRecords, measureAllocated);
    if (!records)
    {
        return std::unexpected(records.error());
    }
    auto objects = store.Files(CacheArea::kContent, measureAllocated);
    if (!objects)
    {
        return std::unexpected(objects.error());
    }
    const auto bytes = TotalBytes(*records) + TotalBytes(*objects);
    const auto allocated = measureAllocated ? TotalBytes(*records, &CacheFile::AllocatedBytes) +
                                                  TotalBytes(*objects, &CacheFile::AllocatedBytes)
                                            : 0;
    KeepDigests(*records);
    KeepDigests(*objects);
    return Inventory{
        .Records = std::move(*records), .Objects = std::move(*objects), .Bytes = bytes, .AllocatedBytes = allocated};
}

Result<References> ReadReferences(const RecordStore& store, const std::string_view target = {})
{
    auto records = [&] -> Result<std::vector<CacheFile>>
    {
        const auto index = store.LockIndex(LockMode::kShared);
        if (!index)
        {
            return std::unexpected(index.error());
        }
        return store.Files(CacheArea::kRecords);
    }();
    if (!records)
    {
        return std::unexpected(records.error());
    }
    KeepDigests(*records);
    References reachable;
    for (const auto& file : *records)
    {
        auto references = store.References(file.Name);
        if (!references)
        {
            if (references.error().Code == ErrorCode::kNotFound)
            {
                continue;
            }
            return std::unexpected(references.error());
        }
        if (!target.empty())
        {
            if (std::ranges::contains(*references, target))
            {
                reachable.emplace(target);
                break;
            }
            continue;
        }
        reachable.insert(references->begin(), references->end());
    }
    return reachable;
}

bool Colder(const CacheFile& first, const CacheFile& second)
{
    if (first.Access == second.Access)
    {
        return first.Name < second.Name;
    }
    return first.Access < second.Access;
}

void Skip(CleanupReport& report, const Error& error)
{
    ++report.Skipped;
    if (error.Code != ErrorCode::kBusy && !report.ProtectionFailure)
    {
        report.ProtectionFailure = error;
    }
}

void Account(RecordStore& store, CleanupReport& report, const std::uint64_t bytes)
{
    report.ReclaimedBytes += bytes;
    store.Metrics().ReclaimedBytes += bytes;
}

Result<bool> SweepObject(RecordStore& store, CleanupReport& report, const CacheFile& file)
{
    // 暂停写者可持有安装锁，回收器跳过该对象后继续处理。
    const auto object = store.LockObject(file.Name, LockMode::kTryExclusive, false);
    if (!object)
    {
        Skip(report, object.error());
        return false;
    }
    const auto lease = store.LockLease(file.Name, LockMode::kTryExclusive, false);
    if (!lease)
    {
        Skip(report, lease.error());
        return false;
    }
    // 索引锁固定记录名单。安装锁阻止新增引用，因此可在释放索引锁后读取记录。
    const auto reachable = ReadReferences(store, file.Name);
    if (!reachable)
    {
        return std::unexpected(reachable.error());
    }
    if (reachable->contains(file.Name))
    {
        return false;
    }
    const auto deleted = store.RemoveFile(CacheArea::kContent, file.Name);
    if (deleted && *deleted)
    {
        ++report.RemovedObjects;
        report.MainBytes -= file.Size;
        Account(store, report, file.Size);
    }
    return deleted;
}

bool HasSequence(const std::string_view suffix)
{
    return std::ranges::count(suffix, '-') == 2 && suffix.find_first_not_of("0123456789-") == std::string_view::npos;
}

bool TemporaryName(const std::string_view name)
{
    constexpr std::string_view kExtension = ".tmp";
    return name.ends_with(kExtension) && HasSequence(name.substr(0, name.size() - kExtension.size()));
}

bool QuarantineName(const std::string_view name)
{
    const auto separator = name.find('-');
    return separator != std::string_view::npos && detail::DigestName(name.substr(0, separator)) &&
           HasSequence(name.substr(separator + 1));
}

Result<void> Prune(RecordStore& store, CleanupReport& report, const CacheArea area, const std::uint64_t limit)
{
    auto files = store.Files(area);
    if (!files)
    {
        return std::unexpected(files.error());
    }
    auto bytes = TotalBytes(*files);
    std::erase_if(*files,
                  [area](const CacheFile& file)
                  {
                      const bool quarantined = area == CacheArea::kQuarantine && QuarantineName(file.Name);
                      return !TemporaryName(file.Name) && !quarantined;
                  });
    std::ranges::sort(*files, Colder);
    for (const auto& file : *files)
    {
        const bool staleStaging = limit == 0 && TemporaryName(file.Name);
        if (bytes <= limit && !staleStaging)
        {
            continue;
        }
        const auto deleted = store.RemoveFile(area, file.Name);
        if (!deleted)
        {
            return std::unexpected(deleted.error());
        }
        if (*deleted)
        {
            bytes -= file.Size;
            Account(store, report, file.Size);
            if (area == CacheArea::kQuarantine)
            {
                ++report.RemovedQuarantineFiles;
            }
            else
            {
                ++report.RemovedTemporaryFiles;
                if (area == CacheArea::kRecords)
                {
                    report.MainBytes = report.MainBytes > file.Size ? report.MainBytes - file.Size : 0;
                }
            }
        }
    }
    return {};
}

Result<void> PruneAuxiliary(RecordStore& store, CleanupReport& report, const CacheOptions& options,
                            const bool explicitRequest, const bool lowSpace)
{
    {
        const auto guard = store.LockTemporary(LockMode::kTryExclusive);
        if (guard)
        {
            auto pruned = Prune(store, report, CacheArea::kTemporary,
                                explicitRequest || lowSpace ? 0 : options.TemporaryBudgetBytes);
            if (!pruned)
            {
                return pruned;
            }
        }
        else
        {
            Skip(report, guard.error());
        }
    }
    const auto index = store.LockIndex(LockMode::kExclusive);
    if (!index)
    {
        return std::unexpected(index.error());
    }
    auto pruned = Prune(store, report, CacheArea::kRecords, 0);
    if (!pruned)
    {
        return pruned;
    }
    return Prune(store, report, CacheArea::kQuarantine, lowSpace ? 0 : options.QuarantineBudgetBytes);
}

Result<bool> BelowReserve(const RecordStore& store, const std::uint64_t reserve)
{
    if (reserve == 0)
    {
        return false;
    }
    const auto available = store.AvailableSpace();
    if (!available)
    {
        return std::unexpected(available.error());
    }
    return *available < reserve;
}

std::uint64_t Threshold(const CacheOptions& options, const double fraction)
{
    if (fraction >= 1)
    {
        return options.MaxSizeBytes;
    }
    return static_cast<std::uint64_t>(static_cast<long double>(options.MaxSizeBytes) * fraction);
}

Result<std::vector<std::string>> Evict(RecordStore& store, CleanupReport& report, const CacheFile& record)
{
    const auto index = store.LockIndex(LockMode::kExclusive);
    if (!index)
    {
        return std::unexpected(index.error());
    }
    const auto current = store.FindFile(CacheArea::kRecords, record.Name);
    if (!current)
    {
        return std::unexpected(current.error());
    }
    if (!*current || (*current)->Access != record.Access || (*current)->Size != record.Size)
    {
        return std::vector<std::string>{};
    }
    auto names = store.References(record.Name);
    if (!names)
    {
        return names;
    }
    const auto deleted = store.RemoveFile(CacheArea::kRecords, record.Name);
    if (!deleted)
    {
        return std::unexpected(deleted.error());
    }
    if (*deleted)
    {
        ++report.RemovedRecords;
        report.MainBytes -= record.Size;
        Account(store, report, record.Size);
    }
    return names;
}
} // namespace

Result<void> detail::ValidateBudget(const Domain& domain, const CacheOptions& options)
{
    const bool valid =
        0 <= options.LowWatermark && options.LowWatermark < options.HighWatermark && options.HighWatermark <= 1;
    if (!valid)
    {
        return std::unexpected(Error{
            .Stage = ErrorStage::kOpenCache,
            .Path = domain.Directory,
            .Key = {},
            .Reason = "expected 0 <= low watermark < high watermark <= 1",
        });
    }
    return {};
}

CacheStats Cache::Counters() const
{
    auto& counters = Store->Metrics();
    CacheStats stats{};
    stats.TaskHits = counters.TaskHits.load();
    stats.Generations = counters.Generations.load();
    stats.NewObjectBytes = counters.NewObjectBytes.load();
    stats.ReusedObjectBytes = counters.ReusedObjectBytes.load();
    stats.CleanupRuns = counters.CleanupRuns.load();
    stats.ReclaimedBytes = counters.ReclaimedBytes.load();
    {
        const std::scoped_lock lock{counters.DegradationMutex};
        stats.Degradations = counters.Degradations;
        stats.LastDegradation = counters.LastDegradation;
    }
    return stats;
}

Result<CacheStats> Cache::Statistics() const
{
    auto stats = Counters();
    if (Options.Mode == CacheMode::kDisabled)
    {
        return stats;
    }
    const auto index = Store->LockIndex(LockMode::kShared, false);
    if (!index && index.error().Code != ErrorCode::kNotFound)
    {
        return std::unexpected(index.error());
    }
    const auto inventory = Inspect(*Store, true);
    if (!inventory)
    {
        return std::unexpected(inventory.error());
    }
    const auto temporary = Store->Files(CacheArea::kTemporary, true);
    const auto quarantine = Store->Files(CacheArea::kQuarantine, true);
    const auto locks = Store->Files(CacheArea::kLocks, true);
    for (const auto* area : {&temporary, &quarantine, &locks})
    {
        if (!*area)
        {
            return std::unexpected(area->error());
        }
    }
    stats.Records = inventory->Records.size();
    stats.UniqueObjects = inventory->Objects.size();
    stats.MainBytes = inventory->Bytes;
    stats.TemporaryBytes = TotalBytes(*temporary);
    stats.QuarantineBytes = TotalBytes(*quarantine);
    stats.OccupiedBytes = inventory->AllocatedBytes + TotalBytes(*temporary, &CacheFile::AllocatedBytes) +
                          TotalBytes(*quarantine, &CacheFile::AllocatedBytes) +
                          TotalBytes(*locks, &CacheFile::AllocatedBytes);
    return stats;
}

Result<CleanupReport> Cache::Cleanup() { return Cleanup(true, Options.MinFreeBytes); }

Result<CleanupReport> Cache::Cleanup(const bool explicitRequest, const std::uint64_t targetFreeBytes)
{
    CleanupReport report{};
    if (Options.Mode == CacheMode::kDisabled || Options.Mode == CacheMode::kReadOnly)
    {
        return report;
    }
    const auto cleanup = Store->LockCleanup();
    if (!cleanup)
    {
        if (cleanup.error().Code == ErrorCode::kBusy)
        {
            Skip(report, cleanup.error());
            return report;
        }
        return std::unexpected(cleanup.error());
    }
    ++Store->Metrics().CleanupRuns;

    auto inventory = [&] -> Result<Inventory>
    {
        const auto index = Store->LockIndex(LockMode::kShared);
        if (!index)
        {
            return std::unexpected(index.error());
        }
        return Inspect(*Store);
    }();
    if (!inventory)
    {
        return std::unexpected(inventory.error());
    }
    report.MainBytes = inventory->Bytes;
    auto space = BelowReserve(*Store, targetFreeBytes);
    if (!space)
    {
        return std::unexpected(space.error());
    }
    const bool overHigh = report.MainBytes != 0 && report.MainBytes >= Threshold(Options, Options.HighWatermark);
    const auto low = Threshold(Options, Options.LowWatermark);
    auto auxiliary = PruneAuxiliary(*Store, report, Options, explicitRequest, *space);
    if (!auxiliary)
    {
        return std::unexpected(auxiliary.error());
    }
    if (!explicitRequest && !overHigh && !*space)
    {
        if (report.ProtectionFailure)
        {
            Store->Degraded(*report.ProtectionFailure);
        }
        return report;
    }

    const auto reachable = ReadReferences(*Store);
    if (!reachable)
    {
        return std::unexpected(reachable.error());
    }

    std::unordered_map<std::string, CacheFile> objects;
    for (auto& object : inventory->Objects)
    {
        if (!reachable->contains(object.Name))
        {
            const auto deleted = SweepObject(*Store, report, object);
            if (!deleted)
            {
                return std::unexpected(deleted.error());
            }
        }
        else
        {
            const auto name = object.Name;
            objects.emplace(name, std::move(object));
        }
    }

    std::ranges::sort(inventory->Records, Colder);
    for (const auto& record : inventory->Records)
    {
        space = BelowReserve(*Store, targetFreeBytes);
        if (!space)
        {
            return std::unexpected(space.error());
        }
        const bool aboveTarget = overHigh && report.MainBytes > low;
        if (!*space && !aboveTarget)
        {
            break;
        }
        const auto references = Evict(*Store, report, record);
        if (!references)
        {
            return std::unexpected(references.error());
        }
        for (const auto& name : *references)
        {
            const auto object = objects.find(name);
            if (object != objects.end())
            {
                const auto deleted = SweepObject(*Store, report, object->second);
                if (!deleted)
                {
                    return std::unexpected(deleted.error());
                }
                if (*deleted)
                {
                    objects.erase(object);
                }
            }
        }
    }
    if (report.ProtectionFailure)
    {
        Store->Degraded(*report.ProtectionFailure);
    }
    return report;
}
} // namespace pg::ddc
