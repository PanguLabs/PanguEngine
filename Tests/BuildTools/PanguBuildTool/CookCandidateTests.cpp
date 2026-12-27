#include "AssetDatabaseProcess.h"
#include "AssetWorkspace.h"
#include "BuiltinBuilder.h"
#include "BuiltinRecipes.h"
#include "CookCandidate.h"
#include "TestWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetCookSession.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>

#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <ios>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using namespace asset_tools::test;
using Json = nlohmann::json;
using namespace std::chrono_literals;

constexpr std::array kOwners{AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}}};
constexpr AssetDomainInputs kDomains{.Owners = kOwners};
constexpr std::array kRoots{ProductId{.Asset = {.Low = 0x1000}}};
constexpr std::string_view kScene =
    R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[],"placements":[],"overrides":[]})";
constexpr std::string_view kChangedScene =
    R"({ "version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[],"placements":[],"overrides":[]})";

class CookCandidate : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error) << error.message();
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto created = pg::test::CreateTestWorkspace(cwd, "Run-" + std::to_string(tick));
        ASSERT_TRUE(created);
        Workspace = *created;
        Source = WorkspaceRoot() / "Game";
        Mounts.front().PhysicalRoot = Source;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Source / "main.scene", std::string(kScene) + ' '));
    }

    [[nodiscard]] ScanRequest Request(std::string_view config = "Windows") const
    {
        return {
            .Mounts = Mounts,
            .Analysis = {.Target = config, .Domains = &kDomains},
            .Cache = {.Directory = WorkspaceRoot() / "database" / config, .Access = AssetCacheAccess::kBuildToolWrite},
        };
    }

    [[nodiscard]] static std::expected<CookPlan, CookError> Plan(CookSession& session)
    {
        return session.Plan(session.Refresh(), {.Roots = kRoots});
    }

    [[nodiscard]] std::filesystem::path Destination() const { return WorkspaceRoot() / "destination"; }
    [[nodiscard]] std::filesystem::path Scratch() const { return WorkspaceRoot() / "scratch"; }
    [[nodiscard]] const std::filesystem::path& SourceRoot() const { return Source; }

    [[nodiscard]] const std::filesystem::path& WorkspaceRoot() const { return Workspace; }

private:
    std::filesystem::path Workspace;
    std::filesystem::path Source;
    std::array<AssetMount, 1> Mounts{AssetMount{.VirtualPrefix = "/Game", .Owner = "game"}};
};

TEST_F(CookCandidate, SingleWriter)
{
    const auto windows = Request();
    const auto other = Request("other");
    auto held = BeginCook(windows, Destination());
    ASSERT_TRUE(held) << held.error().Reason;
    EXPECT_FALSE(BeginCook(windows, WorkspaceRoot() / "other-target"));
    EXPECT_FALSE(BeginCook(other, Destination() / ".." / Destination().filename()));
    const bool retryAfterSecondLockFailure = BeginCook(other, WorkspaceRoot() / "other-target").has_value();
    EXPECT_TRUE(retryAfterSecondLockFailure);

    const auto before = held->Refresh();
    EXPECT_FALSE(before.Stale);
    EXPECT_EQ(before.Cache.Write, AssetCacheWrite::kWritten);
    AssetRegistry registry;
    EXPECT_EQ(registry.Refresh(windows).Cache.Write, AssetCacheWrite::kBusy);
    auto read = windows;
    read.Cache.Access = AssetCacheAccess::kReadOnly;
    EXPECT_EQ(registry.Refresh(read).Cache.Read, AssetCacheRead::kReady);

    const auto race = [](const ScanRequest& firstRequest, const fs::path& firstTarget, const ScanRequest& secondRequest,
                         const fs::path& secondTarget)
    {
        std::barrier ready(2);
        std::atomic<int> successful{};
        const auto writer = [&](const ScanRequest& request, const fs::path& target)
        {
            ready.arrive_and_wait();
            const auto session = BeginCook(request, target);
            if (session)
            {
                ++successful;
            }
            ready.arrive_and_wait();
        };
        std::jthread first(writer, std::cref(firstRequest), std::cref(firstTarget));
        std::jthread second(writer, std::cref(secondRequest), std::cref(secondTarget));
        first.join();
        second.join();
        return successful.load();
    };
    const auto firstRace = Request("race-first");
    const auto secondRace = Request("race-second");
    const auto raceTarget = WorkspaceRoot() / "raced";
    const auto alternateTarget = WorkspaceRoot() / "alternate";
    const auto successfulConcurrentWriters = race(firstRace, raceTarget, secondRace, raceTarget);
    EXPECT_EQ(successfulConcurrentWriters, 1);
    EXPECT_EQ(race(firstRace, raceTarget, firstRace, alternateTarget), 1);

    auto alias = WorkspaceRoot() / "alias";
    std::error_code error;
    fs::create_directory_symlink(raceTarget, alias, error);
    if (error)
    {
        // Windows 未开启目录符号链接权限时仍验证解析到同一根的路径。
        alias = raceTarget / ".." / raceTarget.filename();
    }
    ASSERT_TRUE(fs::equivalent(raceTarget, alias, error));
    ASSERT_FALSE(error);
    EXPECT_EQ(race(firstRace, raceTarget, secondRace, alias), 1);

    const auto abandoned = Request("abandoned");
    const auto abandonedTarget = WorkspaceRoot() / "abandoned-target";
    ASSERT_EQ(RunWorker(SourceRoot(), abandoned.Cache.Directory, abandonedTarget, "abandon-cook", "default"), 0);
    EXPECT_TRUE(BeginCook(abandoned, abandonedTarget));
}

[[nodiscard]] std::string ReadText(const fs::path& path)
{
    const std::ifstream stream(path, std::ios::binary);
    std::ostringstream text;
    text << stream.rdbuf();
    return text.str();
}

struct Receipt
{
    ddc::ContentHash ContentHash;
    ddc::ContentHash InputManifestHash;
    bool operator==(const Receipt&) const = default;
};

TEST_F(CookCandidate, SnapshotChanged)
{
    auto session = BeginCook(Request(), Destination());
    ASSERT_TRUE(session);
    const auto first = Plan(*session);
    ASSERT_TRUE(first) << first.error().Issue.Reason;
    const auto firstTasks = PlanTasks(*first, {.Target = "Windows"});
    ASSERT_TRUE(firstTasks) << firstTasks.error().Reason;
    ASSERT_EQ(firstTasks->size(), 1U);
    const ddc::Domain domain{
        .Type = ddc::DomainType::kNativeProject,
        .Root = SourceRoot(),
        .Directory = WorkspaceRoot() / "Cache",
    };
    auto cache = ddc::OpenCache(domain, {});
    ASSERT_TRUE(cache);
    const auto build = [&](const BuildTask& task) -> ddc::Result<std::vector<BoundProduct>>
    {
        const auto request = DescribeTask(task);
        if (!request)
        {
            return std::unexpected(request.error());
        }
        const auto lease = cache->GetOrBuild(
            *request,
            [&] -> ddc::Result<std::vector<ddc::Value>>
            {
                const auto bytes = EncodeSceneAsset(task);
                if (!bytes)
                {
                    return std::unexpected(
                        ddc::Error{.Stage = ddc::ErrorStage::kGenerate, .Reason = bytes.error().Reason});
                }
                if (const auto verified = VerifyBuildInputs(task); !verified)
                {
                    return std::unexpected(verified.error());
                }
                return std::vector<ddc::Value>{{.Spec = request->ExpectedValues.front(), .Data = *bytes}};
            });
        return lease ? BindProducts(task, *lease) : std::unexpected(lease.error());
    };
    auto products = build(firstTasks->front());
    ASSERT_TRUE(products) << products.error().Reason;
    ASSERT_EQ(products->size(), 1U);
    auto candidate = Materialize(*first, *products, std::nullopt, Scratch());
    ASSERT_TRUE(candidate) << candidate.error().Reason << candidate.error().Path;
    const auto manifestPath = candidate->InputManifest();
    const auto manifestText = ReadText(manifestPath);
    ASSERT_FALSE(manifestText.empty());
    const auto sibling = manifestPath.parent_path() / "unrelated";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(sibling, "keep"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(manifestPath, "damaged manifest"));
    fs::path stagedManifest;
    const CandidateInputs corrupt{
        .AfterWrite = [&](const fs::path& path) -> ddc::Result<void>
        {
            if (path.filename() == "manifest.json")
            {
                stagedManifest = path;
                WriteAssetFixture(path, "wrong staged content");
            }
            return {};
        },
    };
    EXPECT_FALSE(Materialize(*first, *products, std::nullopt, Scratch(), corrupt));
    ASSERT_FALSE(stagedManifest.empty());
    std::error_code stagedError;
    EXPECT_FALSE(fs::exists(stagedManifest.parent_path().parent_path(), stagedError));
    EXPECT_FALSE(stagedError);
    EXPECT_EQ(ReadText(manifestPath), "damaged manifest");
    const auto restored = Materialize(*first, *products, std::nullopt, Scratch());
    EXPECT_TRUE(restored);
    EXPECT_EQ(ReadText(manifestPath), manifestText);
    EXPECT_EQ(ReadText(sibling), "keep");
    EXPECT_TRUE(candidate->Verify());
    auto changedBuffer = firstTasks->front();
    changedBuffer.Inputs.front().Bytes.front() = std::byte{'?'};
    EXPECT_FALSE(VerifyBuildInputs(changedBuffer));
    auto invalid = *products;
    invalid.front().Member = "Scenes/../extra";
    EXPECT_FALSE(Materialize(*first, invalid, std::nullopt, Scratch()));
    invalid.push_back(invalid.front());
    EXPECT_FALSE(Materialize(*first, invalid, std::nullopt, Scratch()));
    const auto faultScratch = WorkspaceRoot() / "fault";
    const auto survivor = faultScratch / "candidate-other";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(survivor / "keep", "other task"));
    fs::path partialMember;
    const CandidateInputs noSpace{
        .AfterWrite = [&](const fs::path& path) -> ddc::Result<void>
        {
            partialMember = path;
            EXPECT_FALSE(ReadText(path).empty());
            WriteAssetFixture(path, "partial");
            return std::unexpected(ddc::Error{
                .Stage = ddc::ErrorStage::kWriteRecord,
                .Path = path,
                .Reason = std::make_error_code(std::errc::no_space_on_device).message(),
                .Code = ddc::ErrorCode::kIo,
            });
        },
    };
    const auto failed = Materialize(*first, *products, std::nullopt, faultScratch, noSpace);
    ASSERT_FALSE(failed);
    ASSERT_FALSE(partialMember.empty());
    EXPECT_EQ(failed.error().Path, partialMember);
    EXPECT_FALSE(fs::exists(partialMember.parent_path().parent_path().parent_path(), stagedError));
    EXPECT_FALSE(stagedError);
    EXPECT_EQ(ReadText(survivor / "keep"), "other task");

    std::optional<Receipt> receipt;
    int handOffs{};
    const auto publish = [&](const CookPlan& plan, const Candidate& result, bool accept = true)
    {
        if (!session->Revalidate(plan) || !result.Verify())
        {
            return false;
        }
        ++handOffs;
        if (accept)
        {
            receipt = Receipt{.ContentHash = result.ContentHash(), .InputManifestHash = result.InputManifestHash()};
        }
        return accept;
    };
    ASSERT_TRUE(publish(*first, *candidate));
    ASSERT_TRUE(receipt);
    const auto original = receipt.value_or(Receipt{});
    const auto previousReceipt = receipt;
    const auto productPath = candidate->OwnerDirectory(products->front().Owner) / products->front().Member;
    const auto originalBytes = ReadText(productPath);
    EXPECT_FALSE(originalBytes.empty());

    const auto sourceFile = SourceRoot() / "main.scene";
    std::error_code error;
    const auto time = fs::last_write_time(sourceFile, error);
    ASSERT_FALSE(error);
    ASSERT_EQ(fs::file_size(sourceFile, error), kChangedScene.size());
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(sourceFile, kChangedScene));
    fs::last_write_time(sourceFile, time, error);
    ASSERT_FALSE(error);
    const auto before = handOffs;
    EXPECT_FALSE(publish(*first, *candidate));
    const int handOffsAfterSourceChange = handOffs - before;
    EXPECT_EQ(handOffsAfterSourceChange, 0);
    const auto receiptAfterFailure = receipt;
    EXPECT_EQ(previousReceipt, receiptAfterFailure);

    const auto changed = Plan(*session);
    ASSERT_TRUE(changed) << changed.error().Issue.Reason;
    EXPECT_FALSE(Materialize(*changed, *products, std::nullopt, Scratch()));
    const auto changedTasks = PlanTasks(*changed, {.Target = "Windows"});
    ASSERT_TRUE(changedTasks);
    products = build(changedTasks->front());
    ASSERT_TRUE(products) << products.error().Reason;
    const auto replacement = Materialize(*changed, *products, std::nullopt, Scratch());
    ASSERT_TRUE(replacement) << replacement.error().Reason;
    const Receipt sameOutput{
        .ContentHash = replacement->ContentHash(),
        .InputManifestHash = replacement->InputManifestHash(),
    };
    EXPECT_EQ(sameOutput.ContentHash, original.ContentHash);
    EXPECT_NE(sameOutput.InputManifestHash, original.InputManifestHash);
    EXPECT_FALSE(publish(*changed, *replacement, false));
    EXPECT_EQ(receipt, previousReceipt);

    auto janitor = ddc::OpenCache(domain, {.MaxSizeBytes = 1});
    ASSERT_TRUE(janitor) << janitor.error().Reason;
    const auto stored = janitor->Statistics();
    ASSERT_TRUE(stored) << stored.error().Reason;
    ASSERT_EQ(stored->UniqueObjects, 1U);
    const auto cacheObject = domain.Directory / "Content" / products->front().Hash.ToHex();
    ASSERT_TRUE(fs::is_regular_file(cacheObject, error));
    ASSERT_FALSE(error);
    const auto reclaimed = janitor->Cleanup();
    ASSERT_TRUE(reclaimed) << reclaimed.error().Reason;
    EXPECT_GT(reclaimed->RemovedRecords, 0U);
    EXPECT_EQ(reclaimed->RemovedObjects, 1U);
    const auto afterCleanup = janitor->Statistics();
    ASSERT_TRUE(afterCleanup) << afterCleanup.error().Reason;
    EXPECT_EQ(afterCleanup->UniqueObjects, 0U);
    EXPECT_EQ(afterCleanup->MainBytes, 0U);
    EXPECT_FALSE(fs::exists(cacheObject, error));
    EXPECT_FALSE(error);
    const auto bytesAfterDeletingCache = ReadText(productPath);
    EXPECT_EQ(bytesAfterDeletingCache, originalBytes);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(SourceRoot() / "late.txt", "unmanaged"));
    EXPECT_FALSE(session->Revalidate(*changed));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(replacement->Directory() / "extra", "unexpected"));
    EXPECT_FALSE(replacement->Verify());

    // 原样文件和已绑定产品不得占用同一 Owner 的成员路径。
    const fs::path relative(products->front().Member);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(SourceRoot() / relative, "raw"));
    const auto observed = ReadAssetInput(changedTasks->front().Inputs.front().File, relative, {});
    ASSERT_TRUE(observed) << observed.error().Reason;
    const std::array raw{RawCookCandidate{.File = *observed, .RuleLocation = "fixture"}};
    const auto collision = session->Plan(session->Refresh(), {.Roots = kRoots, .RawCandidates = raw});
    ASSERT_TRUE(collision) << collision.error().Issue.Reason;
    const auto collisionTasks = PlanTasks(*collision, {.Target = "Windows"});
    ASSERT_TRUE(collisionTasks);
    const auto rebound = build(collisionTasks->front());
    ASSERT_TRUE(rebound);
    EXPECT_FALSE(Materialize(*collision, *rebound, std::nullopt, Scratch()));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        sourceFile,
        R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[{"id":"00000000000000000000000000001001","name":"Added","parent":null,"components":[]}],"placements":[],"overrides":[]})"));
    const auto semanticChange = Plan(*session);
    ASSERT_TRUE(semanticChange) << semanticChange.error().Issue.Reason;
    EXPECT_TRUE(session->Revalidate(*semanticChange));
    EXPECT_FALSE(Materialize(*semanticChange, *rebound, std::nullopt, Scratch()));
    const auto semanticTasks = PlanTasks(*semanticChange, {.Target = "Windows"});
    ASSERT_TRUE(semanticTasks) << semanticTasks.error().Reason;
    const auto current = build(semanticTasks->front());
    ASSERT_TRUE(current) << current.error().Reason;
    EXPECT_NE(current->front().BuildKey, rebound->front().BuildKey);
    EXPECT_NE(current->front().Hash, rebound->front().Hash);
    EXPECT_TRUE(Materialize(*semanticChange, *current, std::nullopt, Scratch()));
}

TEST_F(CookCandidate, ReadersDuringReplace)
{
    const auto request = Request();
    const auto worker = WorkspaceRoot() / "worker.json";
    const auto before = WorkspaceRoot() / "before.json";
    const auto read = WorkspaceRoot() / "reader.json";
    const auto after = WorkspaceRoot() / "after.json";
    const auto staged = WorkspaceRoot() / "worker.json.staged";
    const auto resume = WorkspaceRoot() / "worker.json.resume";
    ASSERT_EQ(RunWorker(SourceRoot(), request.Cache.Directory, before, "write", "default"), 0);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(SourceRoot() / "main.scene", kChangedScene));
    int written{};
    std::jthread replace(
        [&] { written = RunWorker(SourceRoot(), request.Cache.Directory, worker, "pause-write", "default"); });
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    std::error_code error;
    while (!fs::exists(staged, error) && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(5ms);
    }
    EXPECT_TRUE(fs::exists(staged, error));
    EXPECT_EQ(RunWorker(SourceRoot(), request.Cache.Directory, read, "read", "default"), 0);
    EXPECT_EQ(RunWorker(SourceRoot(), request.Cache.Directory, after, "fresh", "default"), 0);
    WriteAssetFixture(resume, "continue");
    replace.join();
    ASSERT_EQ(written, 0);

    Json oldResult;
    Json newResult;
    Json fresh;
    Json reader;
    ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(before, oldResult));
    ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(worker, newResult));
    ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(after, fresh));
    ASSERT_NO_FATAL_FAILURE(ReadWorkerOutput(read, reader));
    ASSERT_NE(oldResult.at("snapshot"), newResult.at("snapshot"));
    const bool completeOld = reader.at("snapshot") == oldResult.at("snapshot");
    const bool completeNew = reader.at("snapshot") == newResult.at("snapshot");
    const bool freshRescan = reader.at("snapshot") == fresh.at("snapshot");
    EXPECT_TRUE(completeOld || completeNew || freshRescan);
}
} // namespace
} // namespace pg::build
