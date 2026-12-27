#include "DerivedDataCache.h"
#include "DerivedDataKey.h"
#include "RecordStore.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <process.h> // IWYU pragma: keep
#else
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/wait.h>
#ifdef __APPLE__
#include <crt_externs.h>
#else
#include <unistd.h>
#endif
#endif

namespace pg::ddc
{
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

class Worker
{
public:
    Worker() = default;
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    Worker(Worker&&) = delete;
    Worker& operator=(Worker&&) = delete;
    ~Worker()
    {
        if (Running())
        {
            Kill();
            static_cast<void>(Wait());
        }
    }

    bool Start(const fs::path& root, const fs::path& mailbox, std::string_view mode, std::string_view variant = "a")
    {
        Mailbox = mailbox;
        std::error_code error;
        if (!fs::create_directories(Mailbox, error))
        {
            return false;
        }
        const fs::path worker{PANGU_DERIVED_DATA_WORKER};
        const std::array arguments{worker, root, Mailbox, fs::path{mode}, fs::path{variant}};
        std::array<fs::path::string_type, arguments.size()> strings;
        std::array<fs::path::value_type*, arguments.size() + 1> pointers{};
        for (std::size_t index = 0; index < arguments.size(); ++index)
        {
#ifdef _WIN32
            strings.at(index) = L"\"" + arguments.at(index).native() + L"\"";
#else
            strings.at(index) = arguments.at(index).native();
#endif
            pointers.at(index) = strings.at(index).data();
        }
#ifdef _WIN32
        const auto process = _wspawnv(_P_NOWAIT, worker.c_str(), pointers.data());
        if (process == -1)
        {
            return false;
        }
        // CRT 返回 intptr_t 形式的进程句柄，Win32 等待与终止接口接收 HANDLE。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        Process = reinterpret_cast<HANDLE>(process);
        return true;
#else
#ifdef __APPLE__
        auto* const environment = *_NSGetEnviron();
#else
        auto* const environment = environ;
#endif
        pid_t process{};
        if (posix_spawn(&process, worker.c_str(), nullptr, nullptr, pointers.data(), environment) != 0)
        {
            return false;
        }
        Process = process;
        return true;
#endif
    }

    [[nodiscard]] bool Signaled(std::string_view name) const
    {
        std::error_code error;
        return fs::exists(Mailbox / name, error);
    }

    [[nodiscard]] bool Await(std::string_view name, std::string_view alternate = {}) const
    {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (Signaled(name) || (!alternate.empty() && Signaled(alternate)))
            {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return false;
    }

    [[nodiscard]] bool Release() const
    {
        std::ofstream signal(Mailbox / "release");
        signal.close();
        return static_cast<bool>(signal);
    }

    void Kill() const
    {
#ifdef _WIN32
        static_cast<void>(TerminateProcess(Process, 99));
#else
        static_cast<void>(kill(Process, SIGKILL));
#endif
    }

    int Wait()
    {
#ifdef _WIN32
        if (WaitForSingleObject(Process, 10000) != WAIT_OBJECT_0)
        {
            return -1;
        }
        DWORD code{};
        const auto result = GetExitCodeProcess(Process, &code);
        CloseHandle(std::exchange(Process, nullptr));
        return result != 0 ? static_cast<int>(code) : -1;
#else
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            int status{};
            const auto result = waitpid(Process, &status, WNOHANG);
            if (result == Process)
            {
                Process = 0;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
            if (result < 0 && errno != EINTR)
            {
                Process = 0;
                return -1;
            }
            std::this_thread::sleep_for(5ms);
        }
        return -1;
#endif
    }

    struct Output
    {
        std::string Name;
        char Payload{};
        char Metadata{};
        int Status{};
        std::string Degradation;
    };

    [[nodiscard]] Output Read() const
    {
        std::ifstream input(Mailbox / "result");
        Output result;
        EXPECT_TRUE(input >> result.Name >> result.Payload >> result.Metadata >> result.Status);
        EXPECT_TRUE(std::getline(input, result.Degradation));
        return result;
    }

    [[nodiscard]] std::string ReadError() const
    {
        std::ifstream input(Mailbox / "result");
        std::string error;
        EXPECT_TRUE(std::getline(input, error));
        return error;
    }

private:
    [[nodiscard]] bool Running() const
    {
#ifdef _WIN32
        return Process != nullptr;
#else
        return Process > 0;
#endif
    }

    fs::path Mailbox;
#ifdef _WIN32
    HANDLE Process{};
#else
    pid_t Process{};
#endif
};

fs::path FixtureRoot()
{
    std::error_code error;
    const auto cwd = fs::current_path(error);
    EXPECT_FALSE(error);
    return cwd / ("Process-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
}

void Race(const fs::path& root, const fs::path& run, int& generations)
{
    Worker first;
    Worker second;
    ASSERT_TRUE(first.Start(root, run / "first", "pause"));
    ASSERT_TRUE(first.Await("generated"));
    ASSERT_TRUE(second.Start(root, run / "second", "normal"));
    ASSERT_TRUE(second.Await("contended", "generated"));
    ASSERT_TRUE(first.Release());
    ASSERT_EQ(first.Wait(), 0);
    ASSERT_EQ(second.Wait(), 0);
    generations = static_cast<int>(first.Signaled("generated")) + static_cast<int>(second.Signaled("generated"));
}

fs::path ObjectPath(const fs::path& root)
{
    const std::array bytes{std::byte{'P'}};
    return root / "Cache" / "Content" / HashBytes(bytes).ToHex();
}

void CorruptObject(const fs::path& root)
{
    std::ofstream corrupt(ObjectPath(root), std::ios::binary);
    corrupt.put('x');
    corrupt.close();
    ASSERT_TRUE(corrupt);
}

TEST(DerivedDataProcess, SingleWriter)
{
    const auto root = FixtureRoot();
    int coldGenerations{};
    ASSERT_NO_FATAL_FAILURE(Race(root, root / "cold", coldGenerations));
    EXPECT_EQ(coldGenerations, 1);

    ASSERT_NO_FATAL_FAILURE(CorruptObject(root));
    int repairGenerations{};
    ASSERT_NO_FATAL_FAILURE(Race(root, root / "repair", repairGenerations));
    EXPECT_EQ(repairGenerations, 1);
}

TEST(DerivedDataProcess, SharedContent)
{
    const auto root = FixtureRoot();
    Worker first;
    Worker second;
    ASSERT_TRUE(first.Start(root, root / "first", "pause"));
    ASSERT_TRUE(first.Await("generated"));
    ASSERT_TRUE(second.Start(root, root / "second", "pause", "b"));
    ASSERT_TRUE(second.Await("generated"));
    ASSERT_TRUE(first.Release());
    ASSERT_TRUE(second.Release());
    ASSERT_EQ(first.Wait(), 0);
    ASSERT_EQ(second.Wait(), 0);
    const auto a = first.Read();
    const auto b = second.Read();
    EXPECT_EQ(a.Status, static_cast<int>(Outcome::kBuilt)) << a.Degradation;
    EXPECT_EQ(b.Status, static_cast<int>(Outcome::kBuilt)) << b.Degradation;
    EXPECT_EQ(a.Payload, b.Payload);
    EXPECT_NE(a.Metadata, b.Metadata);
    EXPECT_NE(a.Name, b.Name);

    const Domain domain{.Type = DomainType::kEngine, .Root = root, .Directory = root / "Cache"};
    auto cache = OpenCache(domain, {});
    ASSERT_TRUE(cache);
    const auto twoKeyStats = cache->Statistics();
    ASSERT_TRUE(twoKeyStats);
    EXPECT_EQ(twoKeyStats->UniqueObjects, 1U);
    EXPECT_EQ(twoKeyStats->Records, 2U);
    BuildKey firstKey;
    firstKey.Bytes.front() = std::byte{1};
    const detail::RecordStore store{domain, {}};
    const auto removed = store.Remove(firstKey);
    ASSERT_TRUE(removed) << (removed ? "" : removed.error().Reason);
    const auto cleanup = cache->Cleanup();
    ASSERT_TRUE(cleanup);
    EXPECT_EQ(cleanup->RemovedObjects, 0U);
    Worker reader;
    ASSERT_TRUE(reader.Start(root, root / "reader", "normal", "b"));
    ASSERT_EQ(reader.Wait(), 0);
    const bool bReadableAfterRemovingA = !reader.Signaled("generated") && reader.Read().Metadata == b.Metadata;
    EXPECT_TRUE(bReadableAfterRemovingA);
}

TEST(DerivedDataCleanup, InFlight)
{
    const auto root = FixtureRoot();
    const Domain domain{.Type = DomainType::kEngine, .Root = root, .Directory = root / "Cache"};
    auto cache = OpenCache(domain, {});
    ASSERT_TRUE(cache);
    Worker active;
    ASSERT_TRUE(active.Start(root, root / "active", "pause-multi"));
    ASSERT_TRUE(active.Await("installed"));
    const auto interim = cache->Statistics();
    ASSERT_TRUE(interim);
    const auto visiblePartialRecords = interim->Records;
    EXPECT_EQ(visiblePartialRecords, 0U);
    EXPECT_EQ(interim->UniqueObjects, 1U);
    const auto duringWrite = cache->Cleanup();
    ASSERT_TRUE(duringWrite);
    const auto deletedWhileProtected = duringWrite->RemovedObjects;
    EXPECT_EQ(deletedWhileProtected, 0U);
    EXPECT_EQ(duringWrite->Skipped, 1U);
    ASSERT_TRUE(active.Release());
    ASSERT_EQ(active.Wait(), 0);

    Request request{.Key = {},
                    .ExpectedValues = {{.Name = "name-a", .Format = "raw", .Version = 1},
                                       {.Name = "secondary", .Format = "raw", .Version = 1}},
                    .Validate = {}};
    request.Key.Bytes.front() = std::byte{1};
    const auto resumed = cache->GetOrBuild(request, {});
    ASSERT_TRUE(resumed);
    EXPECT_EQ(resumed->Status(), Outcome::kHit);
    EXPECT_EQ(resumed->Values().size(), 2U);
    const detail::RecordStore store{domain, {}};
    ASSERT_TRUE(store.Remove(request.Key));
    const auto leased = cache->Cleanup();
    ASSERT_TRUE(leased);
    EXPECT_EQ(leased->RemovedObjects, 0U);
    EXPECT_EQ(leased->Skipped, 2U);

    const auto abandonedRoot = FixtureRoot();
    const Domain abandonedDomain{
        .Type = DomainType::kEngine, .Root = abandonedRoot, .Directory = abandonedRoot / "Cache"};
    Worker abandoned;
    ASSERT_TRUE(abandoned.Start(abandonedRoot, abandonedRoot / "abandoned", "pause-multi"));
    ASSERT_TRUE(abandoned.Await("installed"));
    abandoned.Kill();
    ASSERT_NE(abandoned.Wait(), 0);
    Worker interrupted;
    ASSERT_TRUE(interrupted.Start(abandonedRoot, abandonedRoot / "interrupted", "pause-cleanup"));
    ASSERT_TRUE(interrupted.Await("deleting"));
    interrupted.Kill();
    ASSERT_NE(interrupted.Wait(), 0);
    auto recovery = OpenCache(abandonedDomain, {});
    ASSERT_TRUE(recovery);
    const auto cleanup = recovery->Cleanup();
    ASSERT_TRUE(cleanup);
    const auto reclaimedAfterAbandoningOnlyWriter = cleanup->RemovedObjects;
    EXPECT_EQ(reclaimedAfterAbandoningOnlyWriter, 1U);
    const auto stats = recovery->Statistics();
    ASSERT_TRUE(stats);
    EXPECT_EQ(stats->UniqueObjects, 0U);
}

TEST(DerivedDataCleanup, AbandonedWriterPreservesSharedObject)
{
    const auto root = FixtureRoot();
    const Domain domain{.Type = DomainType::kEngine, .Root = root, .Directory = root / "Cache"};
    Worker committed;
    ASSERT_TRUE(committed.Start(root, root / "committed", "normal"));
    ASSERT_EQ(committed.Wait(), 0);
    auto cache = OpenCache(domain, {});
    ASSERT_TRUE(cache);
    const Value orphan{
        .Spec = {.Name = "orphan", .Format = "raw", .Version = 1}, .Data = {std::byte{'Q'}}, .Metadata = {}};
    Request request{.Key = {}, .ExpectedValues = {orphan.Spec}, .Validate = {}};
    request.Key.Bytes.front() = std::byte{3};
    ASSERT_TRUE(cache->GetOrBuild(request, [&] -> Result<std::vector<Value>> { return std::vector{orphan}; }));
    const detail::RecordStore store{domain, {}};
    ASSERT_TRUE(store.Remove(request.Key));
    const auto orphanPath = domain.Directory / "Content" / HashBytes(orphan.Data).ToHex();
    std::error_code error;
    ASSERT_TRUE(fs::remove(ObjectPath(root), error)) << error.message();
    const auto missing = cache->Statistics();
    ASSERT_TRUE(missing);
    EXPECT_EQ(missing->Records, 1U);
    EXPECT_EQ(missing->UniqueObjects, 1U);

    Worker abandoned;
    ASSERT_TRUE(abandoned.Start(root, root / "abandoned", "pause-install", "b"));
    ASSERT_TRUE(abandoned.Await("installed"));
    EXPECT_TRUE(fs::exists(ObjectPath(root), error));
    EXPECT_TRUE(fs::exists(orphanPath, error));
    const auto pending = cache->Statistics();
    ASSERT_TRUE(pending);
    EXPECT_EQ(pending->Records, 1U);
    EXPECT_EQ(pending->UniqueObjects, 2U);
    abandoned.Kill();
    ASSERT_NE(abandoned.Wait(), 0);
    const auto cleaned = cache->Cleanup();
    ASSERT_TRUE(cleaned);
    EXPECT_EQ(cleaned->RemovedObjects, 1U);
    EXPECT_FALSE(fs::exists(orphanPath, error));
    const auto after = cache->Statistics();
    ASSERT_TRUE(after);
    EXPECT_EQ(after->UniqueObjects, 1U);
    EXPECT_EQ(after->Records, 1U);
    Worker reader;
    ASSERT_TRUE(reader.Start(root, root / "reader", "readonly"));
    ASSERT_EQ(reader.Wait(), 0);
    EXPECT_EQ(reader.Read().Status, static_cast<int>(Outcome::kHit));
    EXPECT_FALSE(reader.Signaled("generated"));
}
TEST(DerivedDataProcess, LiveLeasePreventsReplacement)
{
    const auto root = FixtureRoot();
    Worker first;
    Worker holder;
    Worker direct;
    Worker repaired;
    ASSERT_TRUE(first.Start(root, root / "first", "normal"));
    ASSERT_EQ(first.Wait(), 0);
    ASSERT_TRUE(holder.Start(root, root / "holder", "hold"));
    ASSERT_TRUE(holder.Await("leased"));
    EXPECT_EQ(holder.Read().Status, static_cast<int>(Outcome::kHit));

    ASSERT_NO_FATAL_FAILURE(CorruptObject(root));
    ASSERT_TRUE(direct.Start(root, root / "direct", "normal", "b"));
    ASSERT_EQ(direct.Wait(), 0);
    EXPECT_EQ(direct.Read().Status, static_cast<int>(Outcome::kDirect));
    EXPECT_EQ(direct.Read().Payload, 'P');
    EXPECT_EQ(std::ifstream(ObjectPath(root), std::ios::binary).get(), 'x');

    holder.Kill();
    EXPECT_NE(holder.Wait(), 0);
    ASSERT_TRUE(repaired.Start(root, root / "repaired", "normal", "b"));
    ASSERT_EQ(repaired.Wait(), 0);
    EXPECT_EQ(repaired.Read().Status, static_cast<int>(Outcome::kBuilt));
    EXPECT_EQ(std::ifstream(ObjectPath(root), std::ios::binary).get(), 'P');
}

TEST(DerivedDataProcess, KilledWriterReleasesProtection)
{
    const auto root = FixtureRoot();
    Worker cold;
    Worker first;
    Worker observer;
    Worker next;
    ASSERT_TRUE(cold.Start(root, root / "cold", "readonly"));
    ASSERT_EQ(cold.Wait(), 0);
    EXPECT_EQ(cold.Read().Status, static_cast<int>(Outcome::kDirect));
    std::error_code error;
    EXPECT_FALSE(fs::exists(root / "Cache", error)) << error.message();

    ASSERT_TRUE(first.Start(root, root / "first", "pause-install"));
    ASSERT_TRUE(first.Await("installed"));
    ASSERT_TRUE(observer.Start(root, root / "observer", "readonly"));
    ASSERT_EQ(observer.Wait(), 0);
    EXPECT_EQ(observer.Read().Status, static_cast<int>(Outcome::kDirect));

    ASSERT_TRUE(next.Start(root, root / "next", "normal"));
    ASSERT_TRUE(next.Await("contended"));
    first.Kill();
    EXPECT_NE(first.Wait(), 0);
    ASSERT_EQ(next.Wait(), 0);
    EXPECT_EQ(next.Read().Status, static_cast<int>(Outcome::kBuilt));
}

TEST(DerivedDataProcess, WaitersReceiveSameRepairFailure)
{
    const auto root = FixtureRoot();
    Worker initial;
    Worker repair;
    Worker waiter;
    Worker retry;
    ASSERT_TRUE(initial.Start(root, root / "initial", "normal"));
    ASSERT_EQ(initial.Wait(), 0);
    ASSERT_NO_FATAL_FAILURE(CorruptObject(root));
    ASSERT_TRUE(repair.Start(root, root / "repair", "fail"));
    ASSERT_TRUE(repair.Await("generated"));
    ASSERT_TRUE(waiter.Start(root, root / "waiter", "normal"));
    ASSERT_TRUE(waiter.Await("contended"));
    ASSERT_TRUE(repair.Release());
    ASSERT_EQ(repair.Wait(), 2);
    ASSERT_EQ(waiter.Wait(), 2);
    EXPECT_FALSE(waiter.Signaled("generated"));
    const auto failure = repair.ReadError();
    EXPECT_NE(failure.find("failure-input injected failure"), std::string::npos);
    EXPECT_EQ(waiter.ReadError(), failure);
    ASSERT_TRUE(retry.Start(root, root / "retry", "normal"));
    ASSERT_EQ(retry.Wait(), 0);
    EXPECT_EQ(retry.Read().Status, static_cast<int>(Outcome::kBuilt));
}

TEST(DerivedDataProcess, ReadsConflictFallbackInIndependentProcess)
{
    const auto root = FixtureRoot();
    Worker first;
    Worker verifier;
    Worker reader;
    ASSERT_TRUE(first.Start(root, root / "first", "normal"));
    ASSERT_EQ(first.Wait(), 0);
    ASSERT_TRUE(verifier.Start(root, root / "verifier", "conflict"));
    ASSERT_EQ(verifier.Wait(), 2);
    EXPECT_NE(verifier.ReadError().find("value metadata differ"), std::string::npos);
    BuildKey key;
    key.Bytes.front() = std::byte{1};
    std::error_code error;
    ASSERT_TRUE(fs::exists(root / "Cache" / "Records" / (key.ToHex() + ".conflict"), error)) << error.message();
    ASSERT_TRUE(reader.Start(root, root / "reader", "readonly"));
    ASSERT_EQ(reader.Wait(), 2);
    EXPECT_FALSE(reader.Signaled("generated"));
    EXPECT_NE(reader.ReadError().find("cache key is blocked"), std::string::npos);
}
} // namespace
} // namespace pg::ddc
