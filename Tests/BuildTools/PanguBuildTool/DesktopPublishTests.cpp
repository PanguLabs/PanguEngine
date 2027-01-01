#include "BuiltinCookFixture.h"

#include "DeploymentManifest.h"
#include "DesktopPublish.h"
#include "DirectoryLink.h"
#include "StageBatch.h"
#include "StageCommand.h"
#include "StageRequest.h"
#include "TestWorkspace.h"

#include <AssetCookSession.h>
#include <Deployment/Catalog.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <semaphore>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <corecrt_wprocess.h>
#include <handleapi.h>
#include <minwindef.h>
#include <process.h> // IWYU pragma: keep
#include <processthreadsapi.h>
#include <synchapi.h>
#include <winbase.h>
#include <winerror.h>
#include <winnt.h>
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

namespace pg::build::test
{
namespace
{
using namespace std::chrono_literals;
class DesktopPublish : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = pg::test::CreateTestWorkspace(cwd, std::to_string(stamp));
        ASSERT_TRUE(directory);
        Root = *directory;
    }

    [[nodiscard]] const fs::path& TestRoot() const { return Root; }

private:
    fs::path Root;
};
constexpr std::string_view kProject = "a7820e5409314f2b92de6f077a2e18c3";
constexpr std::string_view kBatch = "abcdef12345678900000000000000001";
constexpr std::string_view kSecond = "abcdef12345678900000000000000002";
constexpr std::string_view kThird = "abcdef12345678900000000000000003";
constexpr std::string_view kFourth = "abcdef12345678900000000000000004";
constexpr std::string_view kFifth = "abcdef12345678900000000000000005";
constexpr std::string_view kSixth = "abcdef12345678900000000000000006";
const deployment::Identity kIdentity{.ProjectId = std::string{kProject}, .Target = "windows-x64-debug"};

[[nodiscard]] Json CreateRequest(const fs::path& root)
{
    WriteAssetFixture(root / "Game/Project.toml",
                      "[project]\nname = 'StageFixture'\nid = '" + std::string{kProject} + "'\n");
    WriteAssetFixture(root / "Game/Assets/note.txt", "original");
    WriteAssetFixture(root / "Game/Assets/Scenes/origin.scene", kEmptyScene);
    WriteAssetFixture(root / "Build/host.bin", "host");
    return {
        {"version", 1},
        {"projectId", kProject},
        {"target", "Windows"},
        {"targetId", {{"platform", "Windows"}, {"architecture", "x64"}, {"configuration", "Debug"}}},
        {"layout", "desktop"},
        {"strategy", "shipping"},
        {"workRoot", "Build/Stage"},
        {"engineRoot", "Engine"},
        {"projectRoot", "Game"},
        {"buildRoot", "Build"},
        {"destination", "Install"},
        {"mounts", Json::array({{{"virtualPrefix", "/Game"}, {"physicalRoot", "Game/Assets"}, {"owner", "game"}}})},
        {"owners", Json::array({{{"domain", "Project"}, {"id", "game"}}})},
        {"initialMappings", Json::array()},
        {"cook", {{"roots", Json::array({"00000000000000000000000000001000"})}}},
        {"cache", {{"mode", "disabled"}}},
        {"tools", Json::object()},
        {"exportedTags", Json::array()},
        {"raw", Json::array({{{"key", "/Game/note.txt"}, {"ruleLocation", "/raw/0"}}})},
        {"supportFiles", Json::array({{{"source", "Build/host.bin"}, {"path", "bin/host.bin"}, {"role", "binary"}}})},
        {"window", {{"title", "Desktop"}, {"width", 640}, {"height", 480}, {"mode", "Windowed"}, {"resizable", true}}},
    };
}

[[nodiscard]] deployment::Checked<deployment::DeploymentView> OpenCurrent(const fs::path& root)
{
    auto source = deployment::OpenFiles(root);
    if (!source)
    {
        return std::unexpected(source.error());
    }
    return deployment::OpenDeployment(std::move(*source), kIdentity, deployment::Layout::kDesktop);
}

[[nodiscard]] bool Readable(const deployment::DeploymentView& view)
{
    return !view.Index.Blocks.empty() &&
           std::ranges::all_of(view.Index.Blocks, [&](const auto& member)
                               { return deployment::ReadBlock(view, member.first).has_value(); });
}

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
        if (Process != decltype(Process){})
        {
            Kill();
            static_cast<void>(Wait());
        }
    }

    [[nodiscard]] bool Start(const fs::path& request, std::string_view batch, const fs::path& mailbox,
                             std::string_view point = "none", std::string_view operation = "pause")
    {
        Mailbox = mailbox;
        std::error_code error;
        if (!fs::create_directory(Mailbox, error))
        {
            return false;
        }
        const fs::path worker{PANGU_STAGE_WORKER};
        const std::array arguments{worker, request, fs::path{batch}, mailbox, fs::path{point}, fs::path{operation}};
        std::array<fs::path::string_type, arguments.size()> names;
        std::array<fs::path::value_type*, arguments.size() + 1> pointers{};
        for (std::size_t index = 0; index < arguments.size(); ++index)
        {
#ifdef _WIN32
            names.at(index) = L"\"" + arguments.at(index).native() + L"\"";
#else
            names.at(index) = arguments.at(index).native();
#endif
            pointers.at(index) = names.at(index).data();
        }
#ifdef _WIN32
        const auto process = _wspawnv(_P_NOWAIT, worker.c_str(), pointers.data());
        if (process == -1)
        {
            return false;
        }
        // CRT 以 intptr_t 返回进程句柄。等待和终止使用 Win32 HANDLE。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
        Process = reinterpret_cast<HANDLE>(process);
        return true;
#else
#ifdef __APPLE__
        auto* const environment = *_NSGetEnviron();
#else
        auto* const environment = environ;
#endif
        return posix_spawn(&Process, worker.c_str(), nullptr, nullptr, pointers.data(), environment) == 0;
#endif
    }

    [[nodiscard]] bool Await(std::string_view point) const
    {
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (Has(point))
            {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return false;
    }

    [[nodiscard]] bool Has(std::string_view name) const
    {
        std::error_code error;
        return fs::is_regular_file(Mailbox / name, error);
    }

    void Release() const { WriteAssetFixture(Mailbox / "resume", "ready"); }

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
        if (WaitForSingleObject(Process, 15000) != WAIT_OBJECT_0)
        {
            return -2;
        }
        DWORD code{};
        const auto status = GetExitCodeProcess(Process, &code);
        CloseHandle(std::exchange(Process, nullptr));
        return status != 0 ? static_cast<int>(code) : -2;
#else
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        while (std::chrono::steady_clock::now() < deadline)
        {
            int status{};
            const auto waited = waitpid(Process, &status, WNOHANG);
            if (waited == Process)
            {
                Process = 0;
                return WIFEXITED(status) ? WEXITSTATUS(status) : 99;
            }
            if (waited < 0 && errno != EINTR)
            {
                Process = 0;
                return -2;
            }
            std::this_thread::sleep_for(5ms);
        }
        return -2;
#endif
    }

    [[nodiscard]] std::string Output() const { return ReadCookFile(Mailbox / "stdout"); }
    [[nodiscard]] std::string Errors() const { return ReadCookFile(Mailbox / "stderr"); }

private:
    fs::path Mailbox;
#ifdef _WIN32
    HANDLE Process{};
#else
    pid_t Process{};
#endif
};

[[nodiscard]] asset_tools::PublishedPair Pair(const PreparedBatch& batch)
{
    return {.CatalogHash = batch.Manifest.CatalogSetHash, .InputManifestHash = batch.Manifest.InputManifestHash};
}

TEST_F(DesktopPublish, CommandCommits)
{
    const auto request = TestRoot() / "request.json";
    auto json = CreateRequest(TestRoot());
    WriteAssetFixture(request, json.dump());
    const auto staged = RunStageRequest(request, kBatch);
    ASSERT_TRUE(staged) << (staged ? "" : Explain(staged.error()));
    EXPECT_EQ(staged->Revision, 1U);
    const auto current = OpenCurrent(staged->DesktopRoot);
    ASSERT_TRUE(current);
    EXPECT_TRUE(Readable(*current));
    EXPECT_EQ(ReadCookFile(staged->DesktopRoot / "Versions" / kBatch / "Assets/note.txt"), "original");
    json.at("raw") = Json::array();
    WriteAssetFixture(request, json.dump());
    const auto empty = RunStageRequest(request, kSecond);
    ASSERT_TRUE(empty) << (empty ? "" : Explain(empty.error()));
    EXPECT_TRUE(fs::is_empty(empty->DesktopRoot / "Versions" / kSecond / "Assets"));
}

TEST_F(DesktopPublish, LockOrder)
{
    const auto request = TestRoot() / "request.json";
    auto json = CreateRequest(TestRoot());
    WriteAssetFixture(request, json.dump());
    Worker first;
    ASSERT_TRUE(first.Start(request, kBatch, TestRoot() / "first", "copy"));
    ASSERT_TRUE(first.Await("copy"));
    EXPECT_FALSE(fs::exists(TestRoot() / "Install/Current.json"));
    EXPECT_TRUE(fs::is_regular_file(TestRoot() / "Build/Stage/Batches" / kBatch / "deployment.json"));

    Worker duplicate;
    ASSERT_TRUE(duplicate.Start(request, kSecond, TestRoot() / "duplicate"));
    const auto duplicateExit = duplicate.Wait();
    const bool secondBusy = duplicateExit == 1 && duplicate.Errors().contains("writer.lock");
    EXPECT_TRUE(secondBusy) << duplicate.Errors();
    const auto alias = TestRoot() / "Alias";
    ASSERT_FALSE(pg::test::CreateDirectoryLink(TestRoot() / "Install", alias));
    json.at("destination") = "Alias";
    json.at("targetId").at("configuration") = "Release";
    const auto otherRequest = TestRoot() / "other.json";
    WriteAssetFixture(otherRequest, json.dump());
    Worker different;
    ASSERT_TRUE(different.Start(otherRequest, kThird, TestRoot() / "different"));
    EXPECT_EQ(different.Wait(), 1);
    EXPECT_TRUE(different.Errors().contains(".pangu-cook.lock")) << different.Errors();
    first.Release();
    const auto firstExit = first.Wait();
    EXPECT_EQ(static_cast<unsigned>(firstExit == 0) + static_cast<unsigned>(duplicateExit == 0), 1U);
    ASSERT_EQ(firstExit, 0) << first.Errors();
    EXPECT_EQ(Json::parse(first.Output(), nullptr, false).value("revision", 0), 1);
    const auto retry = RunStageRequest(request, kFourth);
    EXPECT_TRUE(retry) << (retry ? "" : Explain(retry.error()));
}

TEST_F(DesktopPublish, BeforeCommit)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto root = first->DesktopRoot;
    const auto original = OpenCurrent(root);
    ASSERT_TRUE(original);
    const auto bytes = ReadCookFile(root / "Current.json");
    WriteAssetFixture(root / "user.cfg", "keep");
    WriteAssetFixture(TestRoot() / "Game/Assets/note.txt", "next");
    constexpr std::array kSteps{
        std::pair{kSecond, std::string_view{"copy"}},
        std::pair{kThird, std::string_view{"synchronize"}},
        std::pair{kFourth, std::string_view{"replace-entry"}},
    };
    for (const auto& [batch, point] : kSteps)
    {
        Worker fault;
        ASSERT_TRUE(fault.Start(request, batch, TestRoot() / point, point, "fail"));
        EXPECT_EQ(fault.Wait(), 1);
        EXPECT_TRUE(fault.Errors().contains(point)) << fault.Errors();
        EXPECT_TRUE(fault.Output().empty());
        EXPECT_EQ(ReadCookFile(root / "Current.json"), bytes);
    }
    Worker interrupted;
    ASSERT_TRUE(interrupted.Start(request, kFifth, TestRoot() / "interrupted", "replace-entry"));
    ASSERT_TRUE(interrupted.Await("replace-entry"));
    EXPECT_EQ(ReadCookFile(root / "Current.json"), bytes);
    interrupted.Kill();
    EXPECT_EQ(interrupted.Wait(), 99);
    EXPECT_EQ(ReadCookFile(root / "Current.json"), bytes);
    EXPECT_EQ(ReadCookFile(root / "user.cfg"), "keep");
    EXPECT_TRUE(Readable(*original));
    const auto retry = RunStageRequest(request, kSixth);
    ASSERT_TRUE(retry) << (retry ? "" : Explain(retry.error()));
    EXPECT_EQ(retry->Revision, 2U);
}

TEST_F(DesktopPublish, AfterCommit)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto firstBatch = OpenBatch(*first, kIdentity, kBatch);
    ASSERT_TRUE(firstBatch);
    const auto original = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(original);
    WriteAssetFixture(TestRoot() / "Game/Assets/Scenes/origin.scene", std::string{kEmptyScene} + "\n");
    Worker interrupted;
    ASSERT_TRUE(interrupted.Start(request, kSecond, TestRoot() / "interrupted", "record-publication"));
    ASSERT_TRUE(interrupted.Await("record-publication"));
    interrupted.Kill();
    ASSERT_EQ(interrupted.Wait(), 99);
    EXPECT_TRUE(interrupted.Output().empty());
    const auto reopened = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(reopened);
    EXPECT_EQ(reopened->Entry.Revision, original->Entry.Revision.value_or(0) + 1U);
    EXPECT_NE(reopened->Entry.Root, original->Entry.Root);
    EXPECT_EQ(CatalogSetHash(reopened->Entry.Catalogs), CatalogSetHash(original->Entry.Catalogs));
    EXPECT_NE(reopened->Entry.InputManifestHash, original->Entry.InputManifestHash);
    EXPECT_TRUE(Readable(*original));
    EXPECT_TRUE(Readable(*reopened));
    const auto evidence = TestRoot() / "Build/Stage/Batches" / kSecond / kBatchEvidenceName;
    EXPECT_EQ(ddc::HashBytes(Bytes(ReadCookFile(evidence))).ToHex(), reopened->Entry.InputManifestHash);

    const auto recovered = WithStageRequest(request, kThird,
                                            [&](const StageRequest&, const StageView& view) -> ddc::Result<void>
                                            {
                                                const auto stale = view.Session.ReadPublication(Pair(*firstBatch));
                                                EXPECT_TRUE(stale);
                                                EXPECT_FALSE(stale && stale->has_value());
                                                return {};
                                            });
    ASSERT_TRUE(recovered) << (recovered ? "" : Explain(recovered.error()));

    Worker lost;
    ASSERT_TRUE(lost.Start(request, kThird, TestRoot() / "lost", "receipt", "fail"));
    EXPECT_EQ(lost.Wait(), 1);
    EXPECT_TRUE(lost.Errors().contains("提交结果待核对"));
    EXPECT_TRUE(lost.Output().empty());
    EXPECT_EQ(static_cast<unsigned>(lost.Has("downstream")), 0U);
    const auto committed = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(committed);
    EXPECT_EQ(committed->Entry.Revision, reopened->Entry.Revision.value_or(0) + 1U);
    EXPECT_FALSE(RunStageRequest(request, kThird));
    const auto afterLost = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(afterLost);
    EXPECT_EQ(afterLost->Entry.Revision, committed->Entry.Revision);

    const auto rollback = WithStageRequest(request, kFourth,
                                           [&](const StageRequest&, const StageView& view) -> ddc::Result<void>
                                           {
                                               const auto selected = SelectDesktopVersion(view.Session, *firstBatch);
                                               if (!selected)
                                               {
                                                   return std::unexpected(selected.error());
                                               }
                                               EXPECT_GT(selected->Revision, afterLost->Entry.Revision.value_or(0));
                                               const auto stored = view.Session.ReadPublication(Pair(*firstBatch));
                                               EXPECT_TRUE(stored && stored->has_value());
                                               return {};
                                           });
    ASSERT_TRUE(rollback) << (rollback ? "" : Explain(rollback.error()));
    const auto restored = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->Entry.Root, original->Entry.Root);
    EXPECT_TRUE(Readable(*restored));
}

TEST_F(DesktopPublish, SupportChangesUseIndependentRoot)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto bytes = ReadCookFile(first->DesktopRoot / "Current.json");
    WriteAssetFixture(first->DesktopRoot / "user.cfg", "keep");
    WriteAssetFixture(TestRoot() / "Build/host.bin", "new host");
    const auto second = RunStageRequest(request, kSecond);
    ASSERT_TRUE(second) << (second ? "" : Explain(second.error()));
    EXPECT_NE(second->DesktopRoot, first->DesktopRoot);
    EXPECT_EQ(second->Revision, 1U);
    EXPECT_EQ(ReadCookFile(second->DesktopRoot / "bin/host.bin"), "new host");
    EXPECT_EQ(ReadCookFile(first->DesktopRoot / "bin/host.bin"), "host");
    EXPECT_EQ(ReadCookFile(first->DesktopRoot / "user.cfg"), "keep");
    EXPECT_EQ(ReadCookFile(first->DesktopRoot / "Current.json"), bytes);
    WriteAssetFixture(TestRoot() / "Game/Assets/note.txt", "next");
    const auto next = RunStageRequest(request, kThird);
    ASSERT_TRUE(next) << (next ? "" : Explain(next.error()));
    EXPECT_EQ(next->DesktopRoot, second->DesktopRoot);
    EXPECT_EQ(next->Revision, 2U);
}

TEST_F(DesktopPublish, ReplacedVersionDirectory)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto root = first->DesktopRoot;
    const auto before = ReadCookFile(root / "Current.json");
    WriteAssetFixture(root / "user.cfg", "keep");

    Worker writer;
    ASSERT_TRUE(writer.Start(request, kSecond, TestRoot() / "swap", "replace-entry"));
    ASSERT_TRUE(writer.Await("replace-entry")) << writer.Errors();
    const auto version = root / "Versions" / kSecond;
    const auto substitute = TestRoot() / "substitute";
    std::error_code error;
    fs::copy(version, substitute, fs::copy_options::recursive, error);
    ASSERT_FALSE(error) << error.message();
    WriteAssetFixture(substitute / "unlisted.txt", "external file");
    fs::rename(version, TestRoot() / "preserved", error);
#ifdef _WIN32
    // Windows 的目录句柄可在系统层阻止目录调包。
    if (error == std::errc::permission_denied || error.value() == ERROR_SHARING_VIOLATION)
    {
        writer.Release();
        ASSERT_EQ(writer.Wait(), 0) << writer.Errors();
        EXPECT_FALSE(fs::exists(version / "unlisted.txt"));
        EXPECT_EQ(ReadCookFile(root / "user.cfg"), "keep");
        return;
    }
#endif
    ASSERT_FALSE(error) << error.message();
    fs::rename(substitute, version, error);
    ASSERT_FALSE(error) << error.message();
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    EXPECT_EQ(ReadCookFile(root / "Current.json"), before);
    EXPECT_EQ(ReadCookFile(version / "unlisted.txt"), "external file");
    EXPECT_EQ(ReadCookFile(root / "user.cfg"), "keep");
    const auto current = OpenCurrent(root);
    EXPECT_TRUE(current && Readable(*current));
}

TEST_F(DesktopPublish, InterruptedSupportMarker)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto root = TestRoot() / "Install";
    WriteAssetFixture(root / "user.cfg", "keep");
    Worker interrupted;
    ASSERT_TRUE(interrupted.Start(request, kBatch, TestRoot() / "interrupted", "write-support-marker"));
    ASSERT_TRUE(interrupted.Await("write-support-marker")) << interrupted.Errors();
    interrupted.Kill();
    ASSERT_EQ(interrupted.Wait(), 99);
    EXPECT_FALSE(fs::exists(root / ".pangu-support"));
    EXPECT_FALSE(fs::exists(root / "Current.json"));
    EXPECT_TRUE(interrupted.Output().empty());
    const auto retried = RunStageRequest(request, kSecond);
    ASSERT_TRUE(retried) << (retried ? "" : Explain(retried.error()));
    EXPECT_EQ(retried->Revision, 1U);
    EXPECT_EQ(ReadCookFile(root / "bin/host.bin"), "host");
    EXPECT_EQ(ReadCookFile(root / "user.cfg"), "keep");
}

TEST_F(DesktopPublish, InterruptedSupportCopy)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto root = first->DesktopRoot;
    const auto before = ReadCookFile(root / "Current.json");
    WriteAssetFixture(root / "user.cfg", "keep");
    WriteAssetFixture(TestRoot() / "Build/host.bin", "new host");
    Worker marker;
    ASSERT_TRUE(marker.Start(request, kSecond, TestRoot() / "marker", "write-support-marker"));
    ASSERT_TRUE(marker.Await("write-support-marker")) << marker.Errors();
    marker.Kill();
    ASSERT_EQ(marker.Wait(), 99);
    Worker interrupted;
    ASSERT_TRUE(interrupted.Start(request, kThird, TestRoot() / "interrupted", "write-support-file"));
    ASSERT_TRUE(interrupted.Await("write-support-file")) << interrupted.Errors();
    interrupted.Kill();
    ASSERT_EQ(interrupted.Wait(), 99);
    EXPECT_EQ(ReadCookFile(root / "Current.json"), before);
    EXPECT_EQ(ReadCookFile(root / "bin/host.bin"), "host");
    EXPECT_EQ(ReadCookFile(root / "user.cfg"), "keep");
    Worker failure;
    ASSERT_TRUE(failure.Start(request, kFourth, TestRoot() / "failure", "write-support-file", "fail"));
    EXPECT_EQ(failure.Wait(), 1) << failure.Errors();
    EXPECT_TRUE(failure.Output().empty());
    const auto retried = RunStageRequest(request, kFifth);
    ASSERT_TRUE(retried) << (retried ? "" : Explain(retried.error()));
    EXPECT_NE(retried->DesktopRoot, root);
    EXPECT_EQ(retried->Revision, 1U);
    EXPECT_EQ(ReadCookFile(retried->DesktopRoot / "bin/host.bin"), "new host");
}

TEST_F(DesktopPublish, SupportAppearsWhileCopying)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto root = TestRoot() / "Install";
    const auto user = root / "bin/host.bin";
    Worker writer;
    ASSERT_TRUE(writer.Start(request, kBatch, TestRoot() / "copy", "write-support-file"));
    ASSERT_TRUE(writer.Await("write-support-file")) << writer.Errors();
    ASSERT_FALSE(fs::exists(user));
    WriteAssetFixture(user, "user host");
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    EXPECT_TRUE(writer.Output().empty());
    EXPECT_FALSE(fs::exists(root / "Current.json"));
    EXPECT_EQ(ReadCookFile(user), "user host");
}

TEST_F(DesktopPublish, ConcurrentReader)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto old = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(old);
    WriteAssetFixture(TestRoot() / "Game/Assets/Scenes/origin.scene", std::string{kEmptyScene} + "\n");
    Worker writer;
    ASSERT_TRUE(writer.Start(request, kSecond, TestRoot() / "writer", "replace-entry"));
    ASSERT_TRUE(writer.Await("replace-entry"));
    std::binary_semaphore sawOld{0};
    std::binary_semaphore sawNew{0};
    std::atomic<unsigned> errors{0};
    const std::jthread reader(
        [&](const std::stop_token& stop)
        {
            bool firstRead = true;
            while (!stop.stop_requested())
            {
                const auto current = OpenCurrent(first->DesktopRoot);
                if (!current || !Readable(*current))
                {
                    ++errors;
                    continue;
                }
                if (current->Entry.Revision == 1U && current->Entry.Root == old->Entry.Root)
                {
                    if (std::exchange(firstRead, false))
                    {
                        sawOld.release();
                    }
                }
                else if (current->Entry.Revision == 2U &&
                         current->Entry.Root == StageCompiledRoot(deployment::Layout::kDesktop, kSecond))
                {
                    sawNew.release();
                    return;
                }
                else
                {
                    ++errors;
                }
            }
        });
    ASSERT_TRUE(sawOld.try_acquire_for(10s));
    writer.Release();
    ASSERT_EQ(writer.Wait(), 0) << writer.Errors();
    EXPECT_TRUE(sawNew.try_acquire_for(10s));
    EXPECT_EQ(errors.load(), 0U);
}

TEST_F(DesktopPublish, UserFilesAndInputChanges)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto install = TestRoot() / "Install";
    WriteAssetFixture(install / "CURRENT.JSON", "user entry");
    EXPECT_FALSE(RunStageRequest(request, kBatch));
    EXPECT_EQ(ReadCookFile(install / "CURRENT.JSON"), "user entry");
    std::error_code error;
    ASSERT_TRUE(fs::remove(install / "CURRENT.JSON", error)) << error.message();
    WriteAssetFixture(install / "bin/host.bin", "user host");
    EXPECT_FALSE(RunStageRequest(request, kSecond));
    EXPECT_EQ(ReadCookFile(install / "bin/host.bin"), "user host");
    ASSERT_TRUE(fs::remove(install / "bin/host.bin", error)) << error.message();
    const auto changed = RunStageRequest(request, kThird,
                                         [&](DesktopPublishPoint point) -> ddc::Result<void>
                                         {
                                             if (point == DesktopPublishPoint::kReplaceEntry)
                                             {
                                                 WriteAssetFixture(TestRoot() / "Game/Assets/added.txt", "new");
                                             }
                                             return {};
                                         });
    EXPECT_FALSE(changed);
    EXPECT_FALSE(fs::exists(install / "Current.json"));
}

TEST_F(DesktopPublish, InputChangesWhileVerifyingTarget)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto root = first->DesktopRoot;
    const auto before = ReadCookFile(root / "Current.json");
    Worker writer;
    ASSERT_TRUE(writer.Start(request, kSecond, TestRoot() / "verification", "verify-target"));
    ASSERT_TRUE(writer.Await("verify-target")) << writer.Errors();
    WriteAssetFixture(TestRoot() / "Game/Assets/note.txt", "updated during target verification");
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    const auto errors = writer.Errors();
    EXPECT_TRUE(errors.contains("输入在扫描后已改变") || errors.contains("扫描成员或内容发生变化")) << errors;
    EXPECT_TRUE(writer.Output().empty());
    EXPECT_EQ(ReadCookFile(root / "Current.json"), before);
    const auto current = OpenCurrent(root);
    ASSERT_TRUE(current);
    EXPECT_EQ(current->Entry.Revision, 1U);
    EXPECT_TRUE(Readable(*current));
    EXPECT_EQ(ReadCookFile(root / "Versions" / kBatch / "Assets/note.txt"), "original");
}

void ExpectTargetRewriteRejected(const fs::path& workspace, const fs::path& relative, std::string_view replacement)
{
    const auto request = workspace / "request.json";
    WriteAssetFixture(request, CreateRequest(workspace).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto root = first->DesktopRoot;
    const auto before = ReadCookFile(root / "Current.json");
    Worker writer;
    ASSERT_TRUE(writer.Start(request, kSecond, workspace / "revalidation", "revalidate-inputs"));
    ASSERT_TRUE(writer.Await("revalidate-inputs")) << writer.Errors();
    const auto file = root / relative;
    ASSERT_EQ(ReadCookFile(file).size(), replacement.size());
    std::error_code error;
    const auto timestamp = fs::last_write_time(file, error);
    ASSERT_FALSE(error) << error.message();
    WriteAssetFixture(file, replacement);
    fs::last_write_time(file, timestamp, error);
    ASSERT_FALSE(error) << error.message();
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    EXPECT_TRUE(writer.Output().empty());
    EXPECT_EQ(ReadCookFile(root / "Current.json"), before);
    EXPECT_EQ(ReadCookFile(file), replacement);
}

TEST_F(DesktopPublish, VersionChangesWhileRevalidatingInputs)
{
    ExpectTargetRewriteRejected(TestRoot(), fs::path{"Versions"} / kSecond / "Assets/note.txt", "mutated!");
}

TEST_F(DesktopPublish, SupportChangesWhileRevalidatingInputs)
{
    ExpectTargetRewriteRejected(TestRoot(), "bin/host.bin", "fail");
}

TEST_F(DesktopPublish, VersionMemberAppearsWhileRevalidatingInputs)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto root = TestRoot() / "Install";
    Worker writer;
    ASSERT_TRUE(writer.Start(request, kBatch, TestRoot() / "revalidation", "revalidate-inputs"));
    ASSERT_TRUE(writer.Await("revalidate-inputs")) << writer.Errors();
    const auto extra = root / "Versions" / kBatch / "Assets/extra.txt";
    WriteAssetFixture(extra, "external file");
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    EXPECT_TRUE(writer.Output().empty());
    EXPECT_FALSE(fs::exists(root / "Current.json"));
    EXPECT_EQ(ReadCookFile(extra), "external file");
}

TEST_F(DesktopPublish, EntryAliasAppearsWhileRevalidatingInputs)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto root = TestRoot() / "Install";
    Worker writer;
    ASSERT_TRUE(writer.Start(request, kBatch, TestRoot() / "revalidation", "revalidate-inputs"));
    ASSERT_TRUE(writer.Await("revalidate-inputs")) << writer.Errors();
    const auto alias = root / "current.json";
    WriteAssetFixture(alias, "user entry");
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    EXPECT_TRUE(writer.Output().empty());
    EXPECT_EQ(ReadCookFile(alias), "user entry");
    EXPECT_TRUE(std::ranges::none_of(fs::directory_iterator{root}, [](const fs::directory_entry& member)
                                     { return member.path().filename() == "Current.json"; }));
}

#ifndef _WIN32
constexpr std::string_view kFramework = "Fixture.framework";
constexpr std::string_view kFrameworkBinary = "Versions/A/Fixture";

void PrepareFramework(const fs::path& workspace)
{
    auto request = CreateRequest(workspace);
    const auto framework = workspace / "Build" / kFramework;
    WriteAssetFixture(framework / kFrameworkBinary, "framework-v1");
    WriteAssetFixture(framework / "Versions/A/Resources/Info.plist", "fixture resources");
    std::error_code error;
    fs::permissions(framework / kFrameworkBinary, fs::perms::owner_exec, fs::perm_options::add, error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("A", framework / "Versions/Current", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Versions/Current/Fixture", framework / "Fixture", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Versions/Current/Resources", framework / "Resources", error);
    ASSERT_FALSE(error) << error.message();
    request.emplace("nativeFrameworks", Json::array({{{"source", "Build/Fixture.framework"}, {"path", kFramework}}}));
    WriteAssetFixture(workspace / "request.json", request.dump());
}

TEST_F(DesktopPublish, FrameworkPublishesCompleteNativeUnit)
{
    ASSERT_NO_FATAL_FAILURE(PrepareFramework(TestRoot()));
    const auto request = TestRoot() / "request.json";
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto framework = first->DesktopRoot / kFramework;
    std::error_code error;
    EXPECT_EQ(fs::read_symlink(framework / "Versions/Current", error), "A");
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(fs::read_symlink(framework / "Fixture", error), "Versions/Current/Fixture");
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(fs::read_symlink(framework / "Resources", error), "Versions/Current/Resources");
    ASSERT_FALSE(error) << error.message();
    EXPECT_EQ(ReadCookFile(framework / "Fixture"), "framework-v1");
    EXPECT_EQ(ReadCookFile(framework / "Resources/Info.plist"), "fixture resources");
    EXPECT_NE(fs::status(framework / kFrameworkBinary, error).permissions() & fs::perms::owner_exec, fs::perms::none);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(fs::exists(first->ManifestPath.parent_path() / "Payload" / kFramework / "Fixture"));
    const auto batch = OpenBatch(*first, first->Identity, kBatch);
    ASSERT_TRUE(batch) << (batch ? "" : Explain(batch.error()));
    ASSERT_EQ(batch->Manifest.NativeFrameworks.size(), 1U);
    EXPECT_EQ(batch->Manifest.NativeFrameworks.front().Links.size(), 3U);

    WriteAssetFixture(framework / "user.txt", "keep");
    WriteAssetFixture(TestRoot() / "Build" / kFramework / kFrameworkBinary, "framework-v2");
    const auto updated = RunStageRequest(request, kSecond);
    ASSERT_TRUE(updated) << (updated ? "" : Explain(updated.error()));
    EXPECT_NE(updated->DesktopRoot, first->DesktopRoot);
    EXPECT_EQ(ReadCookFile(framework / "Fixture"), "framework-v1");
    EXPECT_EQ(ReadCookFile(framework / "user.txt"), "keep");
    EXPECT_EQ(ReadCookFile(updated->DesktopRoot / kFramework / "Fixture"), "framework-v2");
}

TEST_F(DesktopPublish, FrameworkRejectsEscapingLinkAndUnownedDirectory)
{
    ASSERT_NO_FATAL_FAILURE(PrepareFramework(TestRoot()));
    const auto request = TestRoot() / "request.json";
    const auto source = TestRoot() / "Build" / kFramework / "Fixture";
    const auto destination = TestRoot() / "Install";
    std::error_code error;
    ASSERT_TRUE(fs::remove(source, error)) << error.message();
    fs::create_symlink("../host.bin", source, error);
    ASSERT_FALSE(error) << error.message();
    const auto escaped = RunStageRequest(request, kBatch);
    ASSERT_FALSE(escaped);
    EXPECT_TRUE(escaped.error().Reason.contains("同一包内"));
    EXPECT_FALSE(fs::exists(destination / "Current.json"));
    ASSERT_TRUE(fs::remove(source, error)) << error.message();
    fs::create_symlink("Versions/Current/Fixture", source, error);
    ASSERT_FALSE(error) << error.message();

    const auto user = destination / kFramework / "user.txt";
    WriteAssetFixture(user, "user framework");
    const auto conflict = RunStageRequest(request, kSecond);
    ASSERT_FALSE(conflict);
    EXPECT_TRUE(conflict.error().Reason.contains("用户文件"));
    EXPECT_FALSE(fs::exists(destination / "Current.json"));
    EXPECT_EQ(ReadCookFile(user), "user framework");
}

TEST_F(DesktopPublish, FrameworkLinkChangesWhileRevalidatingInputs)
{
    ASSERT_NO_FATAL_FAILURE(PrepareFramework(TestRoot()));
    const auto request = TestRoot() / "request.json";
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto before = ReadCookFile(first->DesktopRoot / "Current.json");
    constexpr std::array kBatches{kSecond, kThird};
    const std::array roots{TestRoot() / "Build", first->DesktopRoot};
    for (std::size_t index = 0; index < roots.size(); ++index)
    {
        Worker writer;
        ASSERT_TRUE(writer.Start(request, kBatches.at(index), TestRoot() / std::to_string(index), "revalidate-inputs"));
        ASSERT_TRUE(writer.Await("revalidate-inputs")) << writer.Errors();
        const auto link = roots.at(index) / kFramework / "Fixture";
        std::error_code error;
        ASSERT_TRUE(fs::remove(link, error)) << error.message();
        fs::create_symlink("Versions/A/Fixture", link, error);
        ASSERT_FALSE(error) << error.message();
        writer.Release();
        EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
        EXPECT_TRUE(writer.Output().empty());
        EXPECT_EQ(ReadCookFile(first->DesktopRoot / "Current.json"), before);
        EXPECT_EQ(fs::read_symlink(link, error), "Versions/A/Fixture");
        ASSERT_FALSE(error) << error.message();
        ASSERT_TRUE(fs::remove(link, error)) << error.message();
        fs::create_symlink("Versions/Current/Fixture", link, error);
        ASSERT_FALSE(error) << error.message();
    }
}

TEST_F(DesktopPublish, FrameworkRootReplacedAfterVerifyingSourceBytes)
{
    ASSERT_NO_FATAL_FAILURE(PrepareFramework(TestRoot()));
    const auto request = TestRoot() / "request.json";
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    const auto entry = first->DesktopRoot / "Current.json";
    const auto before = ReadCookFile(entry);

    const auto source = TestRoot() / "Build" / kFramework;
    const auto replacement = TestRoot() / "Build/Replacement.framework";
    std::error_code error;
    fs::copy(source, replacement, fs::copy_options::recursive | fs::copy_options::copy_symlinks, error);
    ASSERT_FALSE(error) << error.message();
    WriteAssetFixture(replacement / kFrameworkBinary, "framework-v2");

    Worker writer;
    ASSERT_TRUE(writer.Start(request, kSecond, TestRoot() / "source-bytes", "reopen-framework-sources"));
    ASSERT_TRUE(writer.Await("reopen-framework-sources")) << writer.Errors();
    fs::rename(source, TestRoot() / "Build/Previous.framework", error);
    ASSERT_FALSE(error) << error.message();
    fs::rename(replacement, source, error);
    ASSERT_FALSE(error) << error.message();
    writer.Release();
    EXPECT_EQ(writer.Wait(), 1) << writer.Errors();
    EXPECT_TRUE(writer.Output().empty());
    EXPECT_EQ(ReadCookFile(entry), before);
    EXPECT_TRUE(writer.Errors().contains("物理身份")) << writer.Errors();
    EXPECT_EQ(ReadCookFile(source / kFrameworkBinary), "framework-v2");
    EXPECT_EQ(ReadCookFile(first->DesktopRoot / kFramework / "Fixture"), "framework-v1");
}
#endif

TEST_F(DesktopPublish, DatabaseReplacementFailure)
{
    const auto request = TestRoot() / "request.json";
    WriteAssetFixture(request, CreateRequest(TestRoot()).dump());
    const auto first = RunStageRequest(request, kBatch);
    ASSERT_TRUE(first) << (first ? "" : Explain(first.error()));
    auto record = fs::path{};
    std::error_code error;
    for (const auto& item : fs::recursive_directory_iterator(TestRoot() / "Build", error))
    {
        if (item.path().filename() == "published.cbor")
        {
            record = item.path();
            break;
        }
    }
    ASSERT_FALSE(record.empty());
    ASSERT_TRUE(fs::remove(record, error)) << error.message();
    ASSERT_TRUE(fs::create_directory(record, error)) << error.message();
    const auto second = RunStageRequest(request, kSecond);
    ASSERT_TRUE(second) << (second ? "" : Explain(second.error()));
    EXPECT_FALSE(second->StateWarning.empty());
    const auto current = OpenCurrent(first->DesktopRoot);
    ASSERT_TRUE(current);
    EXPECT_EQ(current->Entry.Revision, 2U);
    EXPECT_TRUE(Readable(*current));
}
} // namespace
} // namespace pg::build::test
