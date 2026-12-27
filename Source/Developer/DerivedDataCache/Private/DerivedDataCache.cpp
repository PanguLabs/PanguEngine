#include "DerivedDataCache.h"

#include "CacheLocks.h"
#include "DerivedDataKey.h"
#include "RecordStore.h"

#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace pg::ddc
{
namespace
{
std::optional<std::string> FirstDifference(const std::span<const Value> previous, const std::span<const Value> current)
{
    auto after = current.begin();
    std::size_t index = 0;
    for (const Value& before : previous)
    {
        if (before.Spec.Name != after->Spec.Name)
        {
            return "value order at index " + std::to_string(index) + ": " + before.Spec.Name + " vs " +
                   after->Spec.Name;
        }
        if (before.Data != after->Data)
        {
            return "value bytes differ: " + before.Spec.Name;
        }
        if (before.Metadata != after->Metadata)
        {
            return "value metadata differ: " + before.Spec.Name;
        }
        ++after;
        ++index;
    }
    return {};
}
} // namespace

Lease::Lease(const BuildKey key, const Outcome outcome, std::vector<Value> values, std::optional<Error> degradation,
             std::shared_ptr<detail::ObjectProtection> protection)
    : ResultKey{key}
    , ResultOutcome{outcome}
    , ResultValues{std::move(values)}
    , Degraded{std::move(degradation)}
    , Protection{std::move(protection)}
{
}

std::span<const Value> Lease::Values() const { return ResultValues; }
const BuildKey& Lease::Key() const { return ResultKey; }
Outcome Lease::Status() const { return ResultOutcome; }
const std::optional<Error>& Lease::Degradation() const { return Degraded; }

Cache::Cache(const CacheOptions options, std::shared_ptr<detail::RecordStore> store)
    : Options{options}
    , Store{std::move(store)}
{
}

Result<Cache> detail::CacheAccess::Open(const Domain& domain, const CacheOptions& options, StoreAdapter adapter)
{
    auto budget = ValidateBudget(domain, options);
    if (!budget)
    {
        return std::unexpected(std::move(budget.error()));
    }
    auto store = std::make_shared<RecordStore>(domain, std::move(adapter));
    if (options.Mode == CacheMode::kDisabled)
    {
        return Cache{options, std::move(store)};
    }
    auto checked = store->CheckLayout();
    if (!checked)
    {
        return std::unexpected(std::move(checked.error()));
    }
    return Cache{options, std::move(store)};
}

Result<Cache> OpenCache(const Domain& domain, const CacheOptions& options)
{
    return detail::CacheAccess::Open(domain, options);
}

Result<Lease> Cache::GetOrBuild(const Request& request, const Generator& generate)
{
    const bool readOnly = Options.Mode == CacheMode::kReadOnly;
    const bool verify = Options.Mode == CacheMode::kVerify;
    const bool enabled = Options.Mode != CacheMode::kDisabled;
    std::optional<detail::StoredResult> previous;
    std::optional<Error> readFailure;
    std::optional<detail::Guard> writer;
    const auto terminal = [](const Error& error)
    {
        return error.Code == ErrorCode::kConflict || error.Code == ErrorCode::kBudgetExceeded ||
               error.Code == ErrorCode::kValidationUnavailable;
    };
    if (enabled && !verify)
    {
        auto cached = Store->Read(request, Options.MaxResultBytes, readOnly);
        if (cached)
        {
            ++Store->Metrics().TaskHits;
            return Lease{request.Key, Outcome::kHit, std::move(cached->Values), {}, std::move(cached->Protection)};
        }
        if (terminal(cached.error()))
        {
            return std::unexpected(std::move(cached.error()));
        }
        if (readOnly && cached.error().Code == ErrorCode::kIo)
        {
            readFailure = std::move(cached.error());
        }
    }
    if (enabled && !readOnly)
    {
        auto writing = Store->BeginWrite(request.Key);
        if (writing)
        {
            if (writing->Failed)
            {
                return std::unexpected(std::move(*writing->Failed));
            }
            writer = std::move(writing->Writer);
            auto cached = Store->Read(request, Options.MaxResultBytes, false);
            if (cached)
            {
                if (!verify)
                {
                    ++Store->Metrics().TaskHits;
                    return Lease{
                        request.Key, Outcome::kHit, std::move(cached->Values), {}, std::move(cached->Protection)};
                }
                previous = std::move(*cached);
            }
            else if (terminal(cached.error()))
            {
                return std::unexpected(std::move(cached.error()));
            }
            else if (cached.error().Code == ErrorCode::kCorrupt)
            {
                auto quarantined = Store->Quarantine(request.Key);
                if (!quarantined)
                {
                    readFailure = std::move(quarantined.error());
                }
            }
            else if (cached.error().Code == ErrorCode::kIo)
            {
                readFailure = std::move(cached.error());
            }
        }
        else
        {
            // 写保护不可用时，已存在的冲突仍阻断生成和直出。
            auto conflict = Store->CheckConflict(request.Key);
            if (!conflict && conflict.error().Code == ErrorCode::kConflict)
            {
                return std::unexpected(std::move(conflict.error()));
            }
            readFailure = std::move(writing.error());
        }
    }

    const auto fail = [&](Error error) -> Result<Lease>
    {
        if (error.Key.empty())
        {
            error.Key = request.Key.ToHex();
        }
        if (writer)
        {
            auto saved = Store->SaveFailure(request.Key, error);
            if (!saved)
            {
                error.Reason += "; could not share failure: " + saved.error().Reason;
            }
        }
        return std::unexpected(std::move(error));
    };

    if (!generate)
    {
        return fail(Error{.Stage = ErrorStage::kGenerate, .Path = {}, .Key = {}, .Reason = "generator is empty"});
    }
    ++Store->Metrics().Generations;
    auto values = generate();
    if (!values)
    {
        return fail(std::move(values.error()));
    }
    auto validated = detail::ValidateValues(request, *values, Options.MaxResultBytes);
    if (!validated)
    {
        return fail(std::move(validated.error()));
    }
    if (previous)
    {
        auto difference = FirstDifference(previous->Values, *values);
        if (difference)
        {
            auto blocked = Store->Block(request.Key);
            if (!blocked)
            {
                *difference +=
                    " (persistent conflict block failed; limited to the current process: " + blocked.error().Reason +
                    ")";
            }
            return std::unexpected(Error{
                .Stage = ErrorStage::kValidate,
                .Path = {},
                .Key = request.Key.ToHex(),
                .Reason = std::move(*difference),
                .Code = ErrorCode::kConflict,
            });
        }
        return Lease{request.Key, Outcome::kBuilt, std::move(*values), {}, std::move(previous->Protection)};
    }
    if (Options.Mode == CacheMode::kReadOnly && !readFailure)
    {
        readFailure = Error{
            .Stage = ErrorStage::kWriteRecord, .Path = {}, .Key = request.Key.ToHex(), .Reason = "cache is read-only"};
    }
    if (readFailure || Options.Mode == CacheMode::kDisabled)
    {
        if (readFailure)
        {
            Store->Degraded(*readFailure);
        }
        return Lease{request.Key, Outcome::kDirect, std::move(*values), std::move(readFailure)};
    }
    detail::CommitPressure pressure{};
    const auto commit = [&]
    { return Store->Commit(request, *values, Options.MinFreeBytes, Options.AutoCleanup ? &pressure : nullptr); };
    auto committed = commit();
    if (!committed && pressure.TargetFreeBytes != 0)
    {
        const auto cleanup = Cleanup(false, pressure.TargetFreeBytes);
        if (!cleanup)
        {
            Store->Degraded(cleanup.error());
        }
        else
        {
            committed = commit();
        }
    }
    if (!committed)
    {
        if (committed.error().Code == ErrorCode::kConflict)
        {
            return std::unexpected(std::move(committed.error()));
        }
        Store->Degraded(committed.error());
        return Lease{request.Key, Outcome::kDirect, std::move(*values), std::move(committed.error())};
    }
    if (Options.AutoCleanup)
    {
        const auto cleanup = Cleanup(false, Options.MinFreeBytes);
        if (!cleanup)
        {
            Store->Degraded(cleanup.error());
        }
    }
    return Lease{request.Key, Outcome::kBuilt, std::move(*values), {}, std::move(*committed)};
}
} // namespace pg::ddc
