#include "AssetMigration.h"
#include "BuiltinCookFixture.h"
#include "MigrationDocuments.h"
#include "MigrationFixture.h"
#include "MigrationJournal.h"
#include "PathEncoding.h"
#include "StageBatch.h"
#include "StageCommand.h"

#include <AssetCookSession.h>
#include <AssetRegistry.h>
#include <Deployment/Catalog.h>
#include <Deployment/Entry.h>
#include <DirectoryLink.h>
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <corecrt_wprocess.h>
#include <process.h> // IWYU pragma: keep
#else
#include <cerrno>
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
int RunChild(const fs::path& program, const std::vector<fs::path>& args)
{
    std::vector<fs::path::string_type> values;
    values.reserve(args.size());
    for (const auto& argument : args)
    {
#ifdef _WIN32
        values.push_back(L"\"" + argument.native() + L"\"");
#else
        values.push_back(argument.native());
#endif
    }
    std::vector<fs::path::value_type*> argv;
    auto executable = program.native();
    argv.push_back(executable.data());
    for (auto& value : values)
    {
        argv.push_back(value.data());
    }
    argv.push_back(nullptr);
#ifdef _WIN32
    return static_cast<int>(_wspawnv(_P_WAIT, program.c_str(), argv.data()));
#else
    pid_t process{};
#ifdef __APPLE__
    auto* const environment = *_NSGetEnviron();
#else
    auto* const environment = environ;
#endif
    if (posix_spawn(&process, program.c_str(), nullptr, nullptr, argv.data(), environment) != 0)
    {
        return -1;
    }
    int status{};
    while (waitpid(process, &status, 0) < 0)
    {
        if (errno != EINTR)
        {
            return -1;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

struct RecoveryFixture : MigrationFixture
{
    fs::path Receipt;
    fs::path Preview;
    void Initialize()
    {
        ASSERT_NO_FATAL_FAILURE(Prepare());
        Receipt = Copy / "Build/StageReceipt.json";
        Preview = Root / "Preview";
        std::error_code error;
        fs::rename(Stage, Preview, error);
        ASSERT_FALSE(error);
    }

    void PreviousPackage()
    {
        auto old = Policy;
        old.at("target") = "Android";
        old.at("targetId") = {{"platform", "Android"}, {"architecture", "arm64"}, {"configuration", "Debug"}};
        old.at("projectRoot") = plugin::PathToUtf8(Preview, true);
        old.at("mounts").at(0).at("physicalRoot") = plugin::PathToUtf8(Preview / "Assets", true);
        WriteAssetFixture(Request, old.dump());
        const auto staged = RunStageRequest(Request, migration::GenerateId());
        ASSERT_TRUE(staged) << Explain(staged.error());
        WriteAssetFixture(Receipt, EncodeStageReceipt(*staged));
        WriteAssetFixture(Request, Policy.dump());
    }
    void CheckPackage(bool mobile)
    {
        const auto receipt = ReadStageReceipt(Receipt);
        ASSERT_TRUE(receipt) << Explain(receipt.error());
        EXPECT_EQ(receipt->Identity.ProjectId, Plan.Ids.at("Project.toml"));
        EXPECT_EQ(receipt->Identity.Target, mobile ? "android-arm64-debug" : "windows-x64-debug");
        const auto batch = OpenBatch(*receipt, receipt->Identity, receipt->Batch);
        ASSERT_TRUE(batch) << Explain(batch.error());
        const auto& deployment = batch->Deployment;
        ASSERT_TRUE(deployment::ReadBlock(
            deployment, {.Owner = deployment::ProductKey{.Asset = Plan.Ids.at("Scenes/origin.scene")}}));
        for (const auto* name : {"Textures/brick.png", "Textures/tile.png"})
        {
            const auto texture =
                deployment::ReadBlock(deployment, {.Owner = deployment::ProductKey{.Asset = Plan.Ids.at(name)}});
            ASSERT_TRUE(texture);
            const auto magic = Bytes(mobile ? "\xabKTX" : "DDS ");
            EXPECT_TRUE(std::ranges::starts_with(*texture, magic));
        }
    }
};

TEST(MigrationRecovery, InterruptedAtEachWrite)
{
    RecoveryFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Initialize());
    ASSERT_NO_FATAL_FAILURE(fixture.PreviousPackage());
    WriteAssetFixture(fixture.Copy / "user.txt", "untouched");
    AssetTree original;
    AssetTree target;
    CaptureAssetTree(fixture.Copy, original);
    CaptureAssetTree(fixture.Preview, target);
    std::set<fs::path> points{
        "backed-up", "publishing", "publish-failed", "Build/StageReceipt.json", "switching", "Assets/Materials",
    };
    for (const auto& [key, bytes] : target)
    {
        if (bytes && (!original.contains(key) || original.at(key) != bytes))
        {
            points.emplace(key);
        }
    }
    for (const auto& [key, bytes] : original)
    {
        if (bytes && !target.contains(key) && key != "user.txt")
        {
            points.emplace(key);
        }
    }
    ASSERT_TRUE(points.contains("Project.toml"));
    ASSERT_EQ(RunChild(PANGU_MIGRATION_WORKER, {fixture.Root, "publish-error"}), 1);
    AssetTree rolledBack;
    CaptureAssetTree(fixture.Copy, rolledBack);
    ASSERT_EQ(rolledBack, original);
    for (const auto& point : points)
    {
        SCOPED_TRACE(point);
        ASSERT_EQ(RunChild(PANGU_MIGRATION_WORKER, {fixture.Root, point}), 42);
        ASSERT_TRUE(fs::exists(fixture.Copy / migration::kPending));
        if (point == "Project.toml")
        {
            auto policy = fixture.Policy;
            policy.at("projectRoot") = plugin::PathToUtf8(fixture.Copy, true);
            policy.at("mounts").at(0).at("physicalRoot") = plugin::PathToUtf8(fixture.Copy / "Assets", true);
            WriteAssetFixture(fixture.Request, policy.dump());
            const auto blocked = RunStageRequest(fixture.Request, migration::GenerateId());
            ASSERT_FALSE(blocked);
            EXPECT_TRUE(blocked.error().Reason.contains("recover"));
            WriteAssetFixture(fixture.Request, fixture.Policy.dump());
        }
        ASSERT_NO_FATAL_FAILURE(fixture.CheckPackage(point != "Build/StageReceipt.json" && point != "switching" &&
                                                     point != "Project.toml"));
        if (point == "backed-up")
        {
            EXPECT_EQ(RunChild(PANGU_COOK_EXE,
                               {"projects", "--engine-root", PANGU_FORGE_FIXTURE_ROOT, "--project", fixture.Copy}),
                      1);
            EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
        }
        const auto recovered = RecoverMigration(fixture.PlanFile, fixture.Copy);
        ASSERT_TRUE(recovered) << recovered.error();
        ASSERT_TRUE(RecoverMigration(fixture.PlanFile, fixture.Copy));
        AssetTree restored;
        CaptureAssetTree(fixture.Copy, restored);
        ASSERT_EQ(restored, original);
        ASSERT_NO_FATAL_FAILURE(fixture.CheckPackage(true));
        const auto retry = LoadMigration(fixture.Copy / "Project.toml", fixture.PlanFile);
        ASSERT_TRUE(retry);
        EXPECT_EQ(retry->Ids, fixture.Plan.Ids);
    }
    ASSERT_EQ(RunChild(PANGU_COOK_EXE, {"migrate-assets", "apply", "--plan", fixture.PlanFile, "--copy-root",
                                        fixture.Copy, "--request", fixture.Request}),
              0);
    ASSERT_NO_FATAL_FAILURE(fixture.CheckPackage(false));
    for (const auto& [key, bytes] : target)
    {
        if (bytes)
        {
            EXPECT_EQ(ReadCookFile(fixture.Copy / key), *bytes);
        }
    }
    WriteAssetFixture(fixture.Copy / "personal.txt", "keep");
    const auto file = fixture.Copy / "Assets/Materials/tile.material";
    const auto expected = ReadCookFile(file);
    WriteAssetFixture(file, "user change");
    AssetTree edited;
    CaptureAssetTree(fixture.Copy, edited);
    const auto conflict = RecoverMigration(fixture.PlanFile, fixture.Copy);
    ASSERT_FALSE(conflict);
    EXPECT_TRUE(conflict.error().contains("tile.material"));
    AssetTree refused;
    CaptureAssetTree(fixture.Copy, refused);
    EXPECT_EQ(refused, edited);
    WriteAssetFixture(file, expected);
    ASSERT_EQ(RunChild(PANGU_COOK_EXE,
                       {"migrate-assets", "recover", "--plan", fixture.PlanFile, "--copy-root", fixture.Copy}),
              0);
    ASSERT_NO_FATAL_FAILURE(fixture.CheckPackage(true));
    EXPECT_EQ(ReadCookFile(fixture.Copy / "personal.txt"), "keep");
    original.emplace("personal.txt", "keep");
    CaptureAssetTree(fixture.Copy, refused);
    EXPECT_EQ(refused, original);
}

TEST(MigrationRecovery, InterruptedPreparation)
{
    RecoveryFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Initialize());
    AssetTree original;
    CaptureAssetTree(fixture.Copy, original);
    std::error_code error;
    for (const auto* point : {"preparing", "staged", "validating", "archiving"})
    {
        SCOPED_TRACE(point);
        ASSERT_EQ(RunChild(PANGU_MIGRATION_WORKER, {fixture.Root, point}), 42);
        const auto phase = std::string_view{point};
        if (phase == "staged" || phase == "validating")
        {
            ASSERT_TRUE(fs::is_regular_file(fixture.Stage / "AssetStage.json", error));
        }
        else
        {
            ASSERT_FALSE(fs::exists(fixture.Stage, error));
        }
        EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
        if (phase == "validating")
        {
            const auto held = fixture.Root / "held";
            fs::rename(fixture.Stage, held, error);
            ASSERT_FALSE(error);
            WriteAssetFixture(fixture.Stage / "mine", "keep");
            EXPECT_FALSE(RecoverMigration(fixture.PlanFile, fixture.Copy));
            EXPECT_EQ(ReadCookFile(fixture.Stage / "mine"), "keep");
            fs::rename(fixture.Stage, fixture.Root / "user", error);
            ASSERT_FALSE(error);
            fs::rename(held, fixture.Stage, error);
            ASSERT_FALSE(error);
        }
        const auto restored = RecoverMigration(fixture.PlanFile, fixture.Copy);
        ASSERT_TRUE(restored) << restored.error();
        ASSERT_FALSE(fs::exists(fixture.Stage, error));
        EXPECT_TRUE(RecoverMigration(fixture.PlanFile, fixture.Copy));
        AssetTree after;
        CaptureAssetTree(fixture.Copy, after);
        ASSERT_EQ(after, original);
    }
    const auto applied = ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request);
    ASSERT_TRUE(applied) << applied.error();
    ASSERT_NO_FATAL_FAILURE(fixture.CheckPackage(false));
    ASSERT_TRUE(RecoverMigration(fixture.PlanFile, fixture.Copy));
}

TEST(MigrationRecovery, InterruptedCandidates)
{
    RecoveryFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Initialize());
    WriteAssetFixture(fixture.Copy / ".migration-1234567890abcdef1234567890abcdef", "keep");
    AssetTree original;
    CaptureAssetTree(fixture.Copy, original);
    for (const auto* point : {"directory-created", "candidate-ready", "marker-ready"})
    {
        SCOPED_TRACE(point);
        ASSERT_EQ(RunChild(PANGU_MIGRATION_WORKER, {fixture.Root, point}), 42);
        const auto restored = RecoverMigration(fixture.PlanFile, fixture.Copy);
        ASSERT_TRUE(restored) << restored.error();
        AssetTree after;
        CaptureAssetTree(fixture.Copy, after);
        EXPECT_EQ(after, original);
    }
    // 中断后同名目录已被用户替换，恢复不应清理新目录。
    ASSERT_EQ(RunChild(PANGU_MIGRATION_WORKER, {fixture.Root, "Assets/Materials"}), 42);
    const auto materials = fixture.Copy / "Assets/Materials";
    std::error_code error;
    fs::rename(materials, fixture.Root / "held", error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::create_directory(materials, error));
    ASSERT_TRUE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    EXPECT_TRUE(fs::is_directory(materials, error));
}

TEST(MigrationRecovery, StaleInput)
{
    RecoveryFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Initialize());
    std::error_code error;
    const auto path = fixture.Copy / "Assets/Meshes/wall-data.bin";
    const auto before = ReadCookFile(path);
    WriteAssetFixture(path, before + "changed");
    EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
    EXPECT_FALSE(fs::exists(fixture.Stage, error));
    EXPECT_EQ(ReadCookFile(path), before + "changed");
    WriteAssetFixture(path, before);
    const auto alias = fixture.Root / "alias.toml";
    fs::create_hard_link(fixture.Copy / "Project.toml", alias, error);
    ASSERT_FALSE(error);
    AssetTree clean;
    CaptureAssetTree(fixture.Copy, clean);
    EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
    AssetTree unchanged;
    CaptureAssetTree(fixture.Copy, unchanged);
    ASSERT_EQ(unchanged, clean);
    ASSERT_TRUE(fs::remove(alias, error));
    const auto other = fixture.Root / "Other";
    fs::rename(fixture.Copy, other, error);
    ASSERT_FALSE(error);
    EXPECT_FALSE(ApplyMigration(fixture.PlanFile, other, fixture.Request));
    ASSERT_FALSE(pg::test::CreateDirectoryLink(other, fixture.Copy));
    EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
    EXPECT_FALSE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    ASSERT_TRUE(fs::remove(fixture.Copy, error));
    fs::rename(other, fixture.Copy, error);
    ASSERT_FALSE(error);
    WriteAssetFixture(fixture.Copy / "AssetStage.json", "my policy");
    EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
    EXPECT_EQ(ReadCookFile(fixture.Copy / "AssetStage.json"), "my policy");
    ASSERT_TRUE(fs::remove(fixture.Copy / "AssetStage.json", error));
    {
        ScanRequest scan;
        scan.Cache = {.Directory = fixture.Copy / "Build/Database", .Access = AssetCacheAccess::kBuildToolWrite};
        const auto writer = BeginCook(scan, fixture.Copy / "Build/Delivery", {});
        ASSERT_TRUE(writer);
        EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
        EXPECT_FALSE(fs::exists(fixture.Stage, error));
    }
    auto redirected = fixture.Policy;
    redirected.at("buildRoot") = "../Staged/Build";
    WriteAssetFixture(fixture.Request, redirected.dump());
    EXPECT_FALSE(ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request));
    WriteAssetFixture(fixture.Request, fixture.Policy.dump());
    const auto applied = ApplyMigration(fixture.PlanFile, fixture.Copy, fixture.Request);
    ASSERT_TRUE(applied) << applied.error();
    ASSERT_NO_FATAL_FAILURE(fixture.CheckPackage(false));
    const auto plan = ReadCookFile(fixture.PlanFile);
    WriteAssetFixture(fixture.PlanFile, plan + "bad");
    EXPECT_FALSE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    WriteAssetFixture(fixture.PlanFile, plan);
    EXPECT_TRUE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    EXPECT_FALSE(fs::exists(fixture.Receipt, error));
}

TEST(MigrationRecovery, RefusesForeignOrRewoundJournal)
{
    RecoveryFixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Initialize());
    AssetTree original;
    CaptureAssetTree(fixture.Copy, original);
    ASSERT_EQ(RunChild(PANGU_MIGRATION_WORKER, {fixture.Root, "AssetStage.json"}), 42);
    const auto marker = fixture.Copy / migration::kPending;
    const auto record = ReadCookFile(marker);
    auto document = Json::parse(record, nullptr, false);
    ASSERT_TRUE(document.is_object());
    const auto cursor = fixture.PlanFile.parent_path() / document.at("transaction").get<std::string>() / "cursor";
    const auto saved = ReadCookFile(cursor);
    auto progress = Json::parse(saved, nullptr, false);
    ASSERT_TRUE(progress.is_array());
    progress.at(1) = 0;
    WriteAssetFixture(cursor, progress.dump());
    EXPECT_FALSE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    ASSERT_EQ(ReadCookFile(marker), record);
    WriteAssetFixture(cursor, saved);
    document.at("transaction") = "../Copy";
    WriteAssetFixture(marker, document.dump());
    EXPECT_FALSE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    WriteAssetFixture(marker, record);
    const auto other = fixture.Root / "Moved";
    std::error_code error;
    fs::rename(fixture.Copy, other, error);
    ASSERT_FALSE(error);
    fs::copy(other, fixture.Copy, fs::copy_options::recursive, error);
    ASSERT_FALSE(error);
    EXPECT_FALSE(RecoverMigration(fixture.PlanFile, fixture.Copy));
    fs::rename(fixture.Copy, fixture.Root / "Replica", error);
    ASSERT_FALSE(error);
    fs::rename(other, fixture.Copy, error);
    ASSERT_FALSE(error);
    const auto recovered = RecoverMigration(fixture.PlanFile, fixture.Copy);
    ASSERT_TRUE(recovered) << recovered.error();
    AssetTree restored;
    CaptureAssetTree(fixture.Copy, restored);
    EXPECT_EQ(restored, original);
}
} // namespace
} // namespace pg::build::test
