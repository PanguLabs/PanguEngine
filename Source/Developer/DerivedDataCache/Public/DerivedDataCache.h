#pragma once

#include "DerivedDataKey.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace pg::ddc
{
using Bytes = std::vector<std::byte>;

struct Value
{
    ValueSpec Spec;
    Bytes Data;
    // 领域自定义的确定性编码，由 Request::Validate 校验。
    Bytes Metadata;
};

struct Request
{
    BuildKey Key;
    std::vector<ValueSpec> ExpectedValues;
    // 校验未完成时返回 kValidationUnavailable；其余失败表示值不符合领域契约。
    std::function<Result<void>(std::span<const Value>)> Validate;
};

using Generator = std::function<Result<std::vector<Value>>()>;

enum class CacheMode : std::uint8_t
{
    kDisabled,
    kReadOnly,
    kReadWrite,
    kVerify,
};

struct CacheOptions
{
    CacheMode Mode{CacheMode::kReadWrite};
    std::size_t MaxResultBytes{std::size_t{2} * 1024 * 1024 * 1024};
    std::uint64_t MaxSizeBytes{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t MinFreeBytes{};
    double HighWatermark{0.90};
    double LowWatermark{0.75};
    std::uint64_t TemporaryBudgetBytes{std::uint64_t{64} * 1024 * 1024};
    std::uint64_t QuarantineBudgetBytes{std::uint64_t{512} * 1024 * 1024};
    bool AutoCleanup{};
};

struct CacheStats
{
    std::uint64_t TaskHits{};
    std::uint64_t Generations{};
    std::uint64_t UniqueObjects{};
    std::uint64_t NewObjectBytes{};
    std::uint64_t ReusedObjectBytes{};
    std::uint64_t Records{};
    std::uint64_t MainBytes{};
    std::uint64_t TemporaryBytes{};
    std::uint64_t QuarantineBytes{};
    std::uint64_t OccupiedBytes{};
    std::uint64_t CleanupRuns{};
    std::uint64_t ReclaimedBytes{};
    std::uint64_t Degradations{};
    std::optional<Error> LastDegradation;
};

struct CleanupReport
{
    std::uint64_t RemovedRecords{};
    std::uint64_t RemovedObjects{};
    std::uint64_t RemovedTemporaryFiles{};
    std::uint64_t RemovedQuarantineFiles{};
    std::uint64_t ReclaimedBytes{};
    std::uint64_t Skipped{};
    std::uint64_t MainBytes{};
    std::optional<Error> ProtectionFailure;
};

enum class Outcome : std::uint8_t
{
    kHit,
    kBuilt,
    kDirect,
};

namespace detail
{
class RecordStore;
struct ObjectProtection;
struct CacheAccess;
} // namespace detail

class Lease
{
public:
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    Lease(Lease&&) noexcept = default;
    Lease& operator=(Lease&&) noexcept = default;
    ~Lease() = default;

    [[nodiscard]] std::span<const Value> Values() const;
    [[nodiscard]] const BuildKey& Key() const;
    [[nodiscard]] Outcome Status() const;
    [[nodiscard]] const std::optional<Error>& Degradation() const;

private:
    friend class Cache;

    Lease(BuildKey key, Outcome outcome, std::vector<Value> values, std::optional<Error> degradation = {},
          std::shared_ptr<detail::ObjectProtection> protection = {});

    BuildKey ResultKey;
    Outcome ResultOutcome{};
    std::vector<Value> ResultValues;
    std::optional<Error> Degraded;
    std::shared_ptr<detail::ObjectProtection> Protection;
};

class Cache
{
public:
    [[nodiscard]] Result<Lease> GetOrBuild(const Request& request, const Generator& generate);
    // 仅读取本次缓存实例的内存计数。
    [[nodiscard]] CacheStats Counters() const;
    [[nodiscard]] Result<CacheStats> Statistics() const;
    [[nodiscard]] Result<CleanupReport> Cleanup();

private:
    friend struct detail::CacheAccess;

    Cache(CacheOptions options, std::shared_ptr<detail::RecordStore> store);
    [[nodiscard]] Result<CleanupReport> Cleanup(bool explicitRequest, std::uint64_t targetFreeBytes);

    CacheOptions Options;
    std::shared_ptr<detail::RecordStore> Store;
};

[[nodiscard]] Result<Cache> OpenCache(const Domain& domain, const CacheOptions& options);
} // namespace pg::ddc
