#pragma once

#include "CacheLocks.h"
#include "CacheObserver.h"
#include "DerivedDataCache.h"
#include "DerivedDataKey.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::ddc::detail
{
enum class StoreOperation : std::uint8_t
{
    kRead,
    kWrite,
    kRemove,
    kMove,
};

using CommitPoint = Checkpoint;

struct StoreAdapter
{
    std::function<Result<void>(StoreOperation, const std::filesystem::path&)> BeforeOperation;
    std::function<std::filesystem::space_info(const std::filesystem::path&, std::error_code&)> Space;
    std::function<std::chrono::system_clock::time_point()> Now;
    CacheObserver Observer;
};

struct ObjectProtection
{
    std::vector<Guard> Leases;
};

struct CommitPressure
{
    std::uint64_t TargetFreeBytes{};
    std::shared_ptr<ObjectProtection> Protection;
};

struct StoredResult
{
    std::vector<Value> Values;
    std::shared_ptr<ObjectProtection> Protection;
};

struct WriteAccess
{
    Guard Writer;
    std::optional<Error> Failed;
};

enum class CacheArea : std::uint8_t
{
    kRecords,
    kContent,
    kTemporary,
    kQuarantine,
    kLocks,
};

struct CacheFile
{
    std::string Name;
    std::uint64_t Size{};
    std::uint64_t AllocatedBytes{};
    std::filesystem::file_time_type Access;
};

struct RecordStoreCounters
{
    std::atomic_uint64_t TaskHits;
    std::atomic_uint64_t Generations;
    std::atomic_uint64_t NewObjectBytes;
    std::atomic_uint64_t ReusedObjectBytes;
    std::atomic_uint64_t CleanupRuns;
    std::atomic_uint64_t ReclaimedBytes;
    std::mutex DegradationMutex;
    std::uint64_t Degradations{};
    std::optional<Error> LastDegradation;
};

struct CacheAccess
{
    [[nodiscard]] static Result<Cache> Open(const Domain& domain, const CacheOptions& options,
                                            StoreAdapter adapter = {});
};

class RecordStore
{
public:
    RecordStore(Domain domain, StoreAdapter adapter);

    [[nodiscard]] Result<void> CheckLayout() const;
    [[nodiscard]] Result<StoredResult> Read(const Request& request, std::size_t maxResultBytes, bool readOnly) const;
    [[nodiscard]] Result<std::shared_ptr<ObjectProtection>>
    Commit(const Request& request, std::span<const Value> values, std::uint64_t minFreeBytes, CommitPressure* pressure);
    [[nodiscard]] Result<WriteAccess> BeginWrite(const BuildKey& key) const;
    [[nodiscard]] Result<void> SaveFailure(const BuildKey& key, const Error& failure) const;
    [[nodiscard]] Result<Guard> LockIndex(LockMode mode, bool create = true) const;
    [[nodiscard]] Result<Guard> LockObject(std::string_view hash, LockMode mode, bool create = true) const;
    [[nodiscard]] Result<Guard> LockLease(std::string_view hash, LockMode mode, bool create = true) const;
    [[nodiscard]] Result<Guard> LockTemporary(LockMode mode) const;
    [[nodiscard]] Result<Guard> LockCleanup() const;
    [[nodiscard]] Result<std::vector<CacheFile>> Files(CacheArea area, bool measureAllocated = false) const;
    [[nodiscard]] Result<std::optional<CacheFile>> FindFile(CacheArea area, std::string_view name) const;
    [[nodiscard]] Result<std::vector<std::string>> References(std::string_view name) const;
    [[nodiscard]] Result<bool> RemoveFile(CacheArea area, std::string_view name) const;
    [[nodiscard]] Result<std::uint64_t> AvailableSpace() const;
    void Degraded(const Error& error);
    [[nodiscard]] RecordStoreCounters& Metrics() { return Counters; }
    void Reached(Checkpoint point, const BuildKey& key) const;
    [[nodiscard]] Result<void> CheckConflict(const BuildKey& key) const;
    [[nodiscard]] Result<void> Block(const BuildKey& key);
    [[nodiscard]] Result<void> Remove(const BuildKey& key) const;
    [[nodiscard]] Result<void> Quarantine(const BuildKey& key) const;
    [[nodiscard]] std::filesystem::space_info Space(std::error_code& error) const;
    [[nodiscard]] std::chrono::system_clock::time_point Now() const;

private:
    [[nodiscard]] Result<std::optional<Error>> CheckFailure(const BuildKey& key) const;
    Domain CacheDomain;
    StoreAdapter Adapter;
    RecordStoreCounters Counters;
};

[[nodiscard]] Result<void> ValidateValues(const Request& request, std::span<const Value> values,
                                          std::size_t maxResultBytes);
[[nodiscard]] Result<void> ValidateBudget(const Domain& domain, const CacheOptions& options);
[[nodiscard]] bool DigestName(std::string_view name);
} // namespace pg::ddc::detail
