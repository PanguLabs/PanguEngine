#include "CacheObserver.h"
#include "DerivedDataCache.h"
#include "DerivedDataKey.h"
#include "RecordStore.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <latch>
#include <optional>
#include <semaphore>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>  // IWYU pragma: keep
#include <winioctl.h> // IWYU pragma: keep
#endif

namespace pg::ddc
{
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

Domain MakeDomain(const DomainType type = DomainType::kEngine)
{
    std::error_code error;
    const auto cwd = fs::current_path(error);
    EXPECT_FALSE(error);
    const auto root = cwd / ("Cleanup-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    return {.Type = type, .Root = root, .Directory = root / "Cache"};
}

const ValueSpec kRaw{.Name = "raw", .Format = "raw", .Version = 1};

Request MakeRequest(const unsigned char seed)
{
    Request request{.Key = {}, .ExpectedValues = {kRaw}, .Validate = {}};
    request.Key.Bytes.front() = std::byte{seed};
    return request;
}

Result<Lease> Build(Cache& cache, const unsigned char seed, const std::byte payload)
{
    constexpr auto kPayloadBytes = 256;
    return cache.GetOrBuild(
        MakeRequest(seed), [&] -> Result<std::vector<Value>>
        { return std::vector<Value>{{.Spec = kRaw, .Data = Bytes(kPayloadBytes, payload), .Metadata = {}}}; });
}

TEST(DerivedDataCleanup, Watermarks)
{
    const auto domain = MakeDomain();
    const auto other = MakeDomain(DomainType::kNativeProject);
    CacheOptions options{};
    options.LowWatermark = options.HighWatermark;
    const auto equalWatermarksAccepted = OpenCache(domain, options).has_value();
    EXPECT_FALSE(equalWatermarksAccepted);
    options.LowWatermark = 0.75;
    auto now = std::chrono::system_clock::time_point{std::chrono::sys_days{std::chrono::year{2026} / 1 / 1}};
    std::uintmax_t available = 100'000;
    const detail::StoreAdapter adapter{
        .BeforeOperation = {},
        .Space =
            [&](const fs::path&, std::error_code& error)
        {
            error.clear();
            return fs::space_info{.capacity = 100'000, .free = available, .available = available};
        },
        .Now = [&] { return now; },
        .Observer = {},
    };
    auto cache = detail::CacheAccess::Open(domain, options, adapter);
    auto otherCache = OpenCache(other, options);
    ASSERT_TRUE(cache);
    ASSERT_TRUE(otherCache);
    ASSERT_TRUE(Build(*cache, 1, std::byte{'a'}));
    now += 1s;
    ASSERT_TRUE(Build(*cache, 2, std::byte{'b'}));
    now += 1s;
    ASSERT_TRUE(Build(*cache, 3, std::byte{'c'}));
    now += 1s;
    const auto hit = Build(*cache, 1, std::byte{'a'});
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->Status(), Outcome::kHit);
    ASSERT_TRUE(Build(*otherCache, 2, std::byte{'b'}));
    const auto otherStart = otherCache->Statistics();
    ASSERT_TRUE(otherStart);
    const auto otherDomainBefore = otherStart->MainBytes;

    const auto before = cache->Statistics();
    ASSERT_TRUE(before);
    EXPECT_EQ(before->TaskHits, 1U);
    EXPECT_EQ(before->Generations, 3U);
    EXPECT_EQ(before->UniqueObjects, 3U);
    options.MaxSizeBytes = before->MainBytes;
    const auto lowBytes = static_cast<std::uint64_t>(static_cast<double>(options.MaxSizeBytes) * options.LowWatermark);
    auto janitor = detail::CacheAccess::Open(domain, options, adapter);
    ASSERT_TRUE(janitor);
    const auto cleaned = janitor->Cleanup();
    ASSERT_TRUE(cleaned);
    EXPECT_EQ(cleaned->RemovedRecords, 1U);
    EXPECT_EQ(cleaned->RemovedObjects, 1U);
    const auto after = janitor->Statistics();
    ASSERT_TRUE(after);
    const auto unpinnedUsageAfterCleanup = after->MainBytes;
    EXPECT_LE(unpinnedUsageAfterCleanup, lowBytes);
    EXPECT_EQ(after->CleanupRuns, 1U);
    EXPECT_EQ(after->ReclaimedBytes, cleaned->ReclaimedBytes);
    EXPECT_TRUE(janitor->GetOrBuild(MakeRequest(1), {}));
    EXPECT_FALSE(janitor->GetOrBuild(MakeRequest(2), {}));
    EXPECT_TRUE(janitor->GetOrBuild(MakeRequest(3), {}));

    const auto otherEnd = otherCache->Statistics();
    ASSERT_TRUE(otherEnd);
    const auto otherDomainAfter = otherEnd->MainBytes;
    EXPECT_EQ(otherDomainBefore, otherDomainAfter);
    EXPECT_TRUE(otherCache->GetOrBuild(MakeRequest(2), {}));

    available = 50;
    options.MinFreeBytes = 100;
    auto lowSpace = detail::CacheAccess::Open(domain, options, adapter);
    ASSERT_TRUE(lowSpace);
    const auto lowSpaceMiss = Build(*lowSpace, 4, std::byte{'d'});
    ASSERT_TRUE(lowSpaceMiss);
    EXPECT_EQ(lowSpaceMiss->Status(), Outcome::kDirect);
    const auto& degradation = lowSpaceMiss->Degradation();
    ASSERT_TRUE(degradation.has_value());
    EXPECT_EQ(degradation->Code, ErrorCode::kBudgetExceeded);
    const auto degraded = lowSpace->Statistics();
    ASSERT_TRUE(degraded);
    EXPECT_EQ(degraded->Degradations, 1U);
    EXPECT_EQ(degraded->NewObjectBytes, 0U);
}

TEST(DerivedDataCleanup, AutomaticCleanupAndSharedObjects)
{
    const auto domain = MakeDomain();
    auto cache = OpenCache(domain, {});
    ASSERT_TRUE(cache);
    ASSERT_TRUE(Build(*cache, 1, std::byte{'a'}));
    ASSERT_TRUE(Build(*cache, 2, std::byte{'a'}));
    const auto twoKeyStats = cache->Statistics();
    ASSERT_TRUE(twoKeyStats);
    EXPECT_EQ(twoKeyStats->UniqueObjects, 1U);
    EXPECT_EQ(twoKeyStats->NewObjectBytes, twoKeyStats->ReusedObjectBytes);
    EXPECT_EQ(twoKeyStats->Records, 2U);

    CacheOptions options{};
    options.MaxSizeBytes = twoKeyStats->MainBytes + 256;
    options.AutoCleanup = true;
    auto automatic = OpenCache(domain, options);
    ASSERT_TRUE(automatic);
    ASSERT_TRUE(Build(*automatic, 3, std::byte{'c'}));
    const auto after = automatic->Statistics();
    ASSERT_TRUE(after);
    EXPECT_EQ(after->CleanupRuns, 1U);
    EXPECT_GT(after->ReclaimedBytes, 0U);
    EXPECT_TRUE(automatic->GetOrBuild(MakeRequest(3), {}));
}

TEST(DerivedDataCleanup, ReclaimsSpaceForPendingWrite)
{
    for (const std::uintmax_t initialFree : {100U, 150U})
    {
        const auto domain = MakeDomain();
        auto seed = OpenCache(domain, {});
        ASSERT_TRUE(seed);
        ASSERT_TRUE(Build(*seed, 1, std::byte{'a'}));
        auto available = initialFree;
        CacheOptions options{};
        options.MinFreeBytes = 100;
        options.AutoCleanup = true;
        auto cache = detail::CacheAccess::Open(
            domain, options,
            {
                .BeforeOperation = [&](const detail::StoreOperation operation, const fs::path& path) -> Result<void>
                {
                    if (operation == detail::StoreOperation::kRemove)
                    {
                        std::error_code error;
                        const auto bytes = fs::file_size(path, error);
                        EXPECT_FALSE(error);
                        if (!error)
                        {
                            available += bytes;
                        }
                    }
                    return {};
                },
                .Space =
                    [&](const fs::path&, std::error_code& error)
                {
                    error.clear();
                    return fs::space_info{.capacity = 100'000, .free = available, .available = available};
                },
                .Now = {},
                .Observer = {},
            });
        ASSERT_TRUE(cache);
        const auto result = Build(*cache, 2, std::byte{'b'});
        ASSERT_TRUE(result);
        EXPECT_EQ(result->Status(), Outcome::kBuilt) << initialFree;
        EXPECT_FALSE(result->Degradation());
        EXPECT_TRUE(cache->GetOrBuild(MakeRequest(2), {}));
        EXPECT_FALSE(cache->GetOrBuild(MakeRequest(1), {}));
    }
}

TEST(DerivedDataCleanup, KeepsReusableObjectDuringSpaceRecovery)
{
    const auto domain = MakeDomain();
    auto seed = OpenCache(domain, {});
    ASSERT_TRUE(seed);
    ASSERT_TRUE(Build(*seed, 1, std::byte{'a'}));
    ASSERT_TRUE(Build(*seed, 2, std::byte{'b'}));
    const detail::RecordStore store{domain, {}};
    ASSERT_TRUE(store.Remove(MakeRequest(1).Key));
    std::error_code error;
    const auto recordBytes = fs::file_size(domain.Directory / "Records" / MakeRequest(2).Key.ToHex(), error);
    ASSERT_FALSE(error);
    constexpr std::uintmax_t kReusableBytes = 256;
    constexpr std::uintmax_t kReserve = 512;
    auto available = kReserve + recordBytes - kReusableBytes;
    CacheOptions options{};
    options.MinFreeBytes = kReserve;
    options.AutoCleanup = true;
    auto cache = detail::CacheAccess::Open(
        domain, options,
        {
            .BeforeOperation = [&](const detail::StoreOperation operation, const fs::path& path) -> Result<void>
            {
                if (operation == detail::StoreOperation::kRemove)
                {
                    std::error_code statError;
                    const auto bytes = fs::file_size(path, statError);
                    EXPECT_FALSE(statError);
                    if (!statError)
                    {
                        available += bytes;
                    }
                }
                return {};
            },
            .Space =
                [&](const fs::path&, std::error_code& spaceError)
            {
                spaceError.clear();
                return fs::space_info{.capacity = 100'000, .free = available, .available = available};
            },
            .Now = {},
            .Observer = {},
        });
    ASSERT_TRUE(cache);
    const auto result = Build(*cache, 3, std::byte{'a'});
    ASSERT_TRUE(result);
    EXPECT_EQ(result->Status(), Outcome::kBuilt);
    EXPECT_TRUE(cache->GetOrBuild(MakeRequest(3), {}));
    EXPECT_FALSE(cache->GetOrBuild(MakeRequest(2), {}));
    const auto stats = cache->Statistics();
    ASSERT_TRUE(stats);
    EXPECT_EQ(stats->NewObjectBytes, 0U);
    EXPECT_EQ(stats->ReusedObjectBytes, kReusableBytes);
    EXPECT_EQ(stats->UniqueObjects, 1U);
}

TEST(DerivedDataCleanup, MeasuresAllocatedBytes)
{
    const auto domain = MakeDomain();
    const auto directory = domain.Directory / "Content";
    const auto path = directory / BuildKey{}.ToHex();
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(directory, error)) << error.message();
    {
        std::ofstream create(path);
        ASSERT_TRUE(create);
    }
#ifdef _WIN32
    const auto handle =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(handle, INVALID_HANDLE_VALUE);
    DWORD received{};
    const bool sparse = DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &received, nullptr) != 0;
    EXPECT_NE(CloseHandle(handle), 0);
    ASSERT_TRUE(sparse);
#endif
    constexpr auto kLogicalBytes = 8 * 1024 * 1024;
    fs::resize_file(path, kLogicalBytes, error);
    ASSERT_FALSE(error);
    auto cache = OpenCache(domain, {});
    ASSERT_TRUE(cache);
    const auto stats = cache->Statistics();
    ASSERT_TRUE(stats);
    EXPECT_EQ(stats->MainBytes, kLogicalBytes);
    EXPECT_LT(stats->OccupiedBytes, stats->MainBytes);
}

TEST(DerivedDataCleanup, UnavailableProtection)
{
    const auto domain = MakeDomain();
    auto cache = OpenCache(domain, {});
    ASSERT_TRUE(cache);
    ASSERT_TRUE(Build(*cache, 1, std::byte{'a'}));
    const detail::RecordStore store{domain, {}};
    ASSERT_TRUE(store.Remove(MakeRequest(1).Key));
    const auto digest = HashBytes(Bytes(256, std::byte{'a'})).ToHex();
    const auto lock = domain.Directory / "Locks" / ("lease-" + digest);
    std::error_code error;
    ASSERT_TRUE(fs::remove(lock, error)) << error.message();
    ASSERT_TRUE(fs::create_directory(lock, error)) << error.message();
    const auto cleaned = cache->Cleanup();
    ASSERT_TRUE(cleaned);
    EXPECT_EQ(cleaned->RemovedObjects, 0U);
    EXPECT_EQ(cleaned->Skipped, 1U);
    EXPECT_TRUE(cleaned->ProtectionFailure);
    EXPECT_TRUE(fs::is_directory(lock, error));
    EXPECT_TRUE(fs::exists(domain.Directory / "Content" / digest, error));
}

TEST(DerivedDataCleanup, CountsTemporaryProtectionFailureBelowWatermark)
{
    const auto domain = MakeDomain();
    auto cache = OpenCache(domain, {.AutoCleanup = true});
    ASSERT_TRUE(cache);
    ASSERT_TRUE(Build(*cache, 1, std::byte{'a'}));
    const auto lock = domain.Directory / "Locks" / "temporary";
    std::error_code error;
    ASSERT_TRUE(fs::remove(lock, error)) << error.message();
    ASSERT_TRUE(fs::create_directory(lock, error)) << error.message();

    const auto reused = Build(*cache, 2, std::byte{'a'});
    ASSERT_TRUE(reused);
    EXPECT_EQ(reused->Status(), Outcome::kBuilt);
    const auto counters = cache->Counters();
    EXPECT_EQ(counters.CleanupRuns, 2U);
    EXPECT_EQ(counters.Degradations, 1U);
    EXPECT_EQ(counters.LastDegradation.transform([](const Error& failure) { return failure.Path; }),
              std::optional{lock});
}

TEST(DerivedDataCleanup, RetainsConflictMarkersAndLockNodes)
{
    const auto domain = MakeDomain();
    CacheOptions options{};
    options.QuarantineBudgetBytes = 0;
    auto cache = OpenCache(domain, options);
    ASSERT_TRUE(cache);
    ASSERT_TRUE(Build(*cache, 1, std::byte{'a'}));
    const auto key = MakeRequest(1).Key.ToHex();
    const auto conflict = key + ".conflict";
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(domain.Directory / "Quarantine", error) ||
                fs::is_directory(domain.Directory / "Quarantine", error));
    ASSERT_TRUE(static_cast<bool>(std::ofstream(domain.Directory / "Quarantine" / conflict)));
    ASSERT_TRUE(static_cast<bool>(std::ofstream(domain.Directory / "Records" / conflict)));
    const auto quarantined = domain.Directory / "Quarantine" / (key + "-1-2-5");
    {
        std::ofstream output(quarantined);
        output << 'x';
        ASSERT_TRUE(output);
    }
    ASSERT_TRUE(static_cast<bool>(std::ofstream(domain.Directory / "Temporary" / "1-2-3.tmp")));
    ASSERT_TRUE(static_cast<bool>(std::ofstream(domain.Directory / "Records" / "1-2-4.tmp")));
    const auto result = cache->Cleanup();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->RemovedTemporaryFiles, 2U);
    EXPECT_EQ(result->RemovedQuarantineFiles, 1U);
    EXPECT_TRUE(fs::exists(domain.Directory / "Quarantine" / conflict, error));
    EXPECT_TRUE(fs::exists(domain.Directory / "Records" / conflict, error));
    EXPECT_TRUE(fs::exists(domain.Directory / "Locks" / ("key-" + key), error));
}

#ifdef _WIN32
TEST(DerivedDataCleanup, LongResolvedDomain)
{
    const auto fixture = MakeDomain();
    const auto checkout = fixture.Root / L"项目";
    std::error_code error;
    fs::create_directories(checkout, error);
    ASSERT_FALSE(error) << error.message();
    const auto domain = ResolveDomain({
        .Type = DomainType::kNativeProject,
        .BuildRoot = fixture.Root / L"项目构建目录",
        .Checkout = checkout,
    });
    ASSERT_TRUE(domain) << domain.error().Reason;
    auto writer = OpenCache(*domain, {});
    ASSERT_TRUE(writer) << writer.error().Reason;
    const auto request = MakeRequest(1);
    std::string digest;
    {
        const auto built = Build(*writer, 1, std::byte{'a'});
        ASSERT_TRUE(built) << built.error().Reason;
        digest = HashBytes(built->Values().front().Data).ToHex();
    }
    const auto content = domain->Directory / "Content" / digest;
    const auto record = domain->Directory / "Records" / request.Key.ToHex();
    ASSERT_GE(content.native().size(), MAX_PATH);
    ASSERT_GE(record.native().size(), MAX_PATH);
    const auto probe = [](fs::path path)
    {
        path.make_preferred();
        const auto separator = fs::path::preferred_separator;
        return fs::path{std::wstring(2, separator) + L"?" + separator + path.native()};
    };
    ASSERT_TRUE(fs::is_regular_file(probe(record), error));
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::is_regular_file(probe(content), error));
    ASSERT_FALSE(error);

    auto janitor = OpenCache(*domain, {.MaxSizeBytes = 1});
    ASSERT_TRUE(janitor) << janitor.error().Reason;
    const auto cleaned = janitor->Cleanup();
    ASSERT_TRUE(cleaned) << cleaned.error().Reason;
    EXPECT_EQ(cleaned->RemovedRecords, 1U);
    EXPECT_EQ(cleaned->RemovedObjects, 1U);
    EXPECT_EQ(cleaned->MainBytes, 0U);
    EXPECT_FALSE(fs::exists(probe(record), error));
    EXPECT_FALSE(error);
    EXPECT_FALSE(fs::exists(probe(content), error));
    EXPECT_FALSE(error);
}
#endif

TEST(DerivedDataCleanup, SameProcessSingleGeneration)
{
    const auto domain = MakeDomain();
    const auto request = MakeRequest(1);
    std::binary_semaphore generating{0};
    std::binary_semaphore contended{0};
    const auto checkpoint = [&](const detail::Checkpoint point, const BuildKey&)
    {
        if (point == detail::Checkpoint::kKeyContended)
        {
            contended.release();
        }
    };
    detail::StoreAdapter adapter{};
    adapter.Observer.Callback = checkpoint;
    auto cache = detail::CacheAccess::Open(domain, {}, std::move(adapter));
    ASSERT_TRUE(cache);
    auto secondCache = *cache;
    Result<Lease> first = std::unexpected(Error{});
    std::jthread writer(
        [&]
        {
            first = cache->GetOrBuild(
                request,
                [&] -> Result<std::vector<Value>>
                {
                    generating.release();
                    if (!contended.try_acquire_for(5s))
                    {
                        return std::unexpected(
                            Error{.Stage = ErrorStage::kGenerate, .Reason = "second thread did not contend"});
                    }
                    return std::vector<Value>{{.Spec = kRaw, .Data = {std::byte{'a'}}, .Metadata = {}}};
                });
        });
    ASSERT_TRUE(generating.try_acquire_for(5s));
    const auto second = secondCache.GetOrBuild(request, {});
    writer.join();
    ASSERT_TRUE(first) << first.error().Reason;
    ASSERT_TRUE(second) << second.error().Reason;
    EXPECT_EQ(first->Status(), Outcome::kBuilt);
    EXPECT_EQ(second->Status(), Outcome::kHit);
    EXPECT_EQ(secondCache.Counters().Generations, 1U);
}

TEST(DerivedDataCleanup, SameProcessWriterProtection)
{
    const auto domain = MakeDomain();
    std::latch installed{1};
    std::binary_semaphore release{0};
    bool signaledInstall = false;
    bool resumedBeforeTimeout = false;
    int generated = 0;
    const auto request = MakeRequest(1);
    auto writer =
        detail::CacheAccess::Open(domain, {},
                                  {.BeforeOperation = {},
                                   .Space = {},
                                   .Now = {},
                                   .Observer = {.Callback = [&](const detail::Checkpoint point, const BuildKey&)
                                                {
                                                    if (point == detail::Checkpoint::kObjectInstalled)
                                                    {
                                                        signaledInstall = true;
                                                        installed.count_down();
                                                        resumedBeforeTimeout = release.try_acquire_for(5s);
                                                    }
                                                }}});
    auto cleaner = OpenCache(domain, {});
    ASSERT_TRUE(writer);
    ASSERT_TRUE(cleaner);
    std::optional<Result<Lease>> built;
    std::jthread thread(
        [&]
        {
            built = writer->GetOrBuild(request,
                                       [&] -> Result<std::vector<Value>>
                                       {
                                           ++generated;
                                           return std::vector<Value>{
                                               {.Spec = kRaw, .Data = {std::byte{'a'}}, .Metadata = {}}};
                                       });
            // 发生安装前错误时也唤醒测试线程。
            if (!signaledInstall)
            {
                installed.count_down();
            }
        });
    installed.wait();
    const auto result = cleaner->Cleanup();
    release.release();
    thread.join();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->RemovedObjects, 0U);
    EXPECT_EQ(result->Skipped, 1U);
    ASSERT_TRUE(built.has_value());
    ASSERT_TRUE(*built);
    EXPECT_EQ((*built)->Status(), Outcome::kBuilt);
    EXPECT_TRUE(resumedBeforeTimeout);
    EXPECT_EQ(generated, 1);
}
} // namespace
} // namespace pg::ddc
