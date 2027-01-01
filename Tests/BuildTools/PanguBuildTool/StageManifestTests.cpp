#include "StageFixture.h"

#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "CatalogWriter.h"
#include "CookCandidate.h"
#include "DeploymentManifest.h"
#include "DirectoryLink.h"
#include "StageBatch.h"
#include "StageDirectory.h"

#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/resource.h>
#endif

namespace pg::build::test
{
namespace
{
using StageManifest = StageFixture;

[[nodiscard]] pg::build::StageRequest BatchRequest(const CookWorkspace& workspace, std::string batch)
{
    const auto cook = test::StageRequest(workspace);
    return {
        .Cook = cook,
        .Identity = {.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = "windows-x64"},
        .Batch = std::move(batch),
        .Layout = deployment::Layout::kBundle,
        .Strategy = CookMode::kShipping,
        .WorkRoot = cook.ScratchRoot,
        .Window = {.Title = "Stage fixture"},
    };
}

[[nodiscard]] ddc::Result<StageReceipt> RunBatch(const pg::build::StageRequest& request)
{
    ddc::Result<StageReceipt> receipt = std::unexpected(ddc::Error{});
    auto cooked = CookForStage(request.Cook,
                               [&](const StageView& stage) -> ddc::Result<void>
                               {
                                   receipt = PrepareBatch(stage, request);
                                   if (!receipt)
                                   {
                                       return std::unexpected(receipt.error());
                                   }
                                   return {};
                               });
    if (!cooked)
    {
        return std::unexpected(std::move(cooked.error()));
    }
    return receipt;
}

void RemoveFixtureDirectory(fs::path path)
{
#ifdef _WIN32
    // 测试工件路径与 DDC 的散列子目录组合后可超过 Win32 默认长度。
    const auto& native = path.make_preferred().native();
    path = native.starts_with(LR"(\\)") ? fs::path{LR"(\\?\UNC\)" + native.substr(2)} : fs::path{LR"(\\?\)" + native};
#endif
    std::error_code error;
    fs::remove_all(path, error);
    ASSERT_FALSE(error) << error.message() << " " << path;
}

TEST_F(StageManifest, PositiveList)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    workspace.Write("readme.txt", "required");
    workspace.Write("foreign.unknown", "unselected");
    workspace.Write("Developer/notes.txt", "notes");
    workspace.Write("Model.gltf",
                    R"({"asset":{"version":"2.0"},"buffers":[{"uri":"vertices.bin","byteLength":4},false]})");
    workspace.Write("vertices.bin", "data");
    workspace.Write(
        "Model.gltf.meta",
        R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})");

    auto request = BatchRequest(workspace, "positive");
    const auto raw = ScanAssets(request.Cook.Scan.Mounts);
    ASSERT_TRUE(raw.Complete);
    const auto anchor = std::ranges::find(raw.Files, "/Game/scenes/origin.scene", &FileRecord::Key);
    ASSERT_NE(anchor, raw.Files.end());
    std::vector<RawCookCandidate> candidates;
    for (const std::string_view path :
         {"readme.txt", "foreign.unknown", "Developer/notes.txt", "Model.gltf", "vertices.bin"})
    {
        const auto file = ReadAssetInput(*anchor, path, raw.Files);
        ASSERT_TRUE(file) << file.error().Reason;
        candidates.push_back({.File = *file, .RuleLocation = file->Key == "/Game/readme.txt" ? "/raw/0" : ""});
    }
    request.Cook.Selection.RawCandidates = candidates;
    const auto receipt = RunBatch(request);
    ASSERT_TRUE(receipt) << Explain(receipt.error());
    const auto opened = OpenBatch(*receipt, request.Identity, request.Batch);
    ASSERT_TRUE(opened) << Explain(opened.error());
    std::set<std::string> rawNames;
    for (const auto& member : opened->Manifest.Members)
    {
        if (member.Category == MemberCategory::kRaw)
        {
            rawNames.insert(fs::path(member.Path).filename().string());
        }
    }
    EXPECT_EQ(rawNames, (std::set<std::string>{"readme.txt"}));
    EXPECT_EQ(opened->Manifest.RawDecisions.at("/Game/readme.txt").RuleLocation, "/raw/0");
    EXPECT_EQ(opened->Manifest.RawDecisions.size(), candidates.size());
    EXPECT_TRUE(opened->Payload.Read("Assets/readme.txt", 8));
    EXPECT_FALSE(OpenBatch(*receipt, request.Identity, "old"));
    EXPECT_FALSE(RunBatch(request));

    WriteAssetFixture(opened->PayloadRoot / "surplus.bin", "extra");
    const auto extraMember = OpenBatch(*receipt, request.Identity, request.Batch);
    EXPECT_FALSE(extraMember);
    std::error_code error;
    ASSERT_TRUE(fs::remove(opened->PayloadRoot / "surplus.bin", error));
    ASSERT_FALSE(error);
    ASSERT_TRUE(fs::remove(opened->PayloadRoot / "Assets/readme.txt", error));
    const auto missingMember = OpenBatch(*receipt, request.Identity, request.Batch);
    EXPECT_FALSE(missingMember);
    WriteAssetFixture(opened->PayloadRoot / "Assets/readme.txt", "changed!");
    EXPECT_FALSE(OpenBatch(*receipt, request.Identity, request.Batch));

    const auto model = std::ranges::find(candidates, "/Game/model.gltf",
                                         [](const auto& item) -> const auto& { return item.File.Key; });
    ASSERT_NE(model, candidates.end());
    auto conflicting = *model;
    conflicting.RuleLocation = "/raw/conflict";
    request.Cook.Selection.RawCandidates = std::span{&conflicting, 1};
    request.Batch = "managed-conflict";
    EXPECT_FALSE(RunBatch(request));
}

TEST_F(StageManifest, ManagedCustomExtension)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = BatchRequest(workspace, "managed-fixture");
    const auto disk = ScanAssets(request.Cook.Scan.Mounts);
    const auto observed = std::ranges::find(disk.Files, "/Game/scenes/origin.scene", &FileRecord::Key);
    ASSERT_NE(observed, disk.Files.end());
    ASSERT_TRUE(observed->PhysicalIdentity);
    std::vector<RawCookCandidate> candidates;
    for (const std::string_view path : {"day.palette", "day.palette.meta", "day.swatches"})
    {
        // 构造规则层遇到同一受管原件时的记录。无需启动自定义 Importer。
        auto file = *observed;
        file.Key = "/Game/Colors/" + std::string{path};
        file.OriginalPath = fs::path{"Colors"} / path;
        candidates.push_back({.File = std::move(file)});
    }
    request.Cook.Selection.RawCandidates = candidates;
    request.Cook.Selection.Mounts = request.Cook.Scan.Mounts;
    request.Cook.Selection.Domains = kDomains;
    request.Cook.Selection.Mode = CookMode::kDevelopment;
    AssetRegistry registry;
    const auto refreshed = registry.Refresh(request.Cook.Scan);
    const auto development = PlanCook(refreshed, request.Cook.Selection);
    ASSERT_TRUE(development) << development.error().Issue.Reason;
    const bool managedAsRaw = !development->RawMembers.empty();
    EXPECT_FALSE(managedAsRaw);
    EXPECT_EQ(development->RawDecisions.size(), 3U);
    ASSERT_TRUE(std::ranges::all_of(development->RawDecisions,
                                    [](const auto& item) { return item.second.Exclusion == "managed-input"; }));

    candidates.front().RuleLocation = "/shipping/raw/0";
    request.Cook.Selection.Mode = CookMode::kShipping;
    const auto conflict = PlanCook(refreshed, request.Cook.Selection);
    ASSERT_FALSE(conflict);
    std::set<std::string> conflictLocations{conflict.error().Issue.Location};
    for (const auto& issue : conflict.error().AdditionalIssues)
    {
        conflictLocations.insert(issue.Location);
    }
    EXPECT_EQ(conflictLocations.size(), 2U);
}

TEST_F(StageManifest, RejectsCandidateChanges)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = BatchRequest(workspace, "candidate-fault");
    for (const std::string_view fault : {"extra", "missing", "spelling", "hash"})
    {
        request.Batch = fault;
        bool reached = false;
        const auto cooked =
            CookForStage(request.Cook,
                         [&](const StageView& view) -> ddc::Result<void>
                         {
                             reached = true;
                             const auto& [owner, members] = *view.Candidate.Members().begin();
                             const auto from = view.Candidate.OwnerDirectory(owner) / members.front().Path;
                             std::error_code error;
                             if (request.Batch == "extra")
                             {
                                 WriteAssetFixture(view.Candidate.Directory() / "unknown.bin", "extra");
                             }
                             else if (request.Batch == "missing")
                             {
                                 EXPECT_TRUE(fs::remove(from, error));
                             }
                             else if (request.Batch == "spelling")
                             {
                                 fs::rename(from, from.parent_path() / ("case-" + from.filename().string()), error);
                                 EXPECT_FALSE(error);
                                 auto filename = from.filename().string();
                                 filename.back() =
                                     static_cast<char>(std::toupper(static_cast<unsigned char>(filename.back())));
                                 fs::rename(from.parent_path() / ("case-" + from.filename().string()),
                                            from.parent_path() / filename, error);
                             }
                             else
                             {
                                 auto bytes = ReadCookFile(from);
                                 bytes.front() = bytes.front() == '!' ? '?' : '!';
                                 WriteAssetFixture(from, bytes);
                             }
                             EXPECT_FALSE(error);
                             const auto receipt = PrepareBatch(view, request);
                             EXPECT_FALSE(receipt);
                             return receipt ? ddc::Result<void>{} : std::unexpected(receipt.error());
                         });
        EXPECT_TRUE(reached);
        EXPECT_FALSE(cooked);
        EXPECT_FALSE(fs::exists(request.WorkRoot / "Batches" / request.Batch / kDeploymentManifestName));
    }
}

TEST_F(StageManifest, RejectsCandidateCaseCollision)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto request = BatchRequest(workspace, "mixed-case");
    bool reached{};
    const auto cooked = CookForStage(request.Cook,
                                     [&](const StageView& view) -> ddc::Result<void>
                                     {
                                         reached = true;
                                         // 测试主动破坏非 const Candidate
                                         // 持有的表。在区分大小写的卷上也写入第二个物理成员。
                                         // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                                         auto& table = const_cast<Candidate::MemberTable&>(view.Candidate.Members());
                                         auto& [owner, members] = *table.begin();
                                         const auto& first = members.front();
                                         auto alias = first;
                                         alias.Path.back() = static_cast<char>(
                                             std::toupper(static_cast<unsigned char>(alias.Path.back())));
                                         EXPECT_NE(alias.Path, first.Path);
                                         const auto root = view.Candidate.OwnerDirectory(owner);
                                         if (!fs::exists(root / alias.Path))
                                         {
                                             WriteAssetFixture(root / alias.Path, ReadCookFile(root / first.Path));
                                         }
                                         members.push_back(std::move(alias));
                                         EXPECT_FALSE(MakeCatalogs(view, request.Identity, {}));
                                         const auto receipt = PrepareBatch(view, request);
                                         EXPECT_FALSE(receipt);
                                         return receipt ? ddc::Result<void>{} : std::unexpected(receipt.error());
                                     });
    EXPECT_TRUE(reached);
    EXPECT_FALSE(cooked);
    EXPECT_FALSE(fs::exists(request.WorkRoot / "Batches" / request.Batch / kDeploymentManifestName));
}

TEST_F(StageManifest, RejectsBatchDirectoryRedirection)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = BatchRequest(workspace, "original");
    const auto receipt = RunBatch(request);
    ASSERT_TRUE(receipt) << Explain(receipt.error());
    ASSERT_TRUE(OpenBatch(*receipt, request.Identity, request.Batch));

    const auto batches = request.WorkRoot / "Batches";
    const auto elsewhere = TestRoot() / "Outside";
    std::error_code error;
    fs::rename(batches, elsewhere, error);
    ASSERT_FALSE(error) << error.message();
    error = pg::test::CreateDirectoryLink(elsewhere, batches);
    ASSERT_FALSE(error) << error.message();
    EXPECT_FALSE(OpenBatch(*receipt, request.Identity, request.Batch));
    request.Batch = "redirection";
    EXPECT_FALSE(RunBatch(request));
    EXPECT_FALSE(fs::exists(elsewhere / request.Batch));
}

TEST_F(StageManifest, WritesThroughFixedDirectory)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const auto root = TestRoot() / "Root";
    const auto original = TestRoot() / "Original";
    std::error_code error;
    ASSERT_TRUE(fs::create_directories(root, error)) << error.message();
    const auto fixed = StageDirectory::Open(root);
    ASSERT_TRUE(fixed) << Explain(fixed.error());
    fs::rename(root, original, error);
#ifdef _WIN32
    ASSERT_TRUE(error);
    const auto& retained = root;
#else
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::create_directories(root, error)) << error.message();
    const auto& retained = original;
#endif
    ASSERT_TRUE(fixed->Write("Deep/member.txt", Bytes("fixed")));
    EXPECT_EQ(ReadCookFile(retained / "Deep/member.txt"), "fixed");
    ASSERT_TRUE(fixed->Write("temporary.json", Bytes("main")));
    ASSERT_TRUE(fixed->Rename("temporary.json", "Current.json"));
    ASSERT_TRUE(fixed->Write("other.json", Bytes("next")));
    EXPECT_FALSE(fixed->Rename("other.json", "Current.json"));
    EXPECT_EQ(ReadCookFile(retained / "Current.json"), "main");
    ASSERT_TRUE(fixed->Rename("other.json", "Current.json", StageRenameMode::kReplace));
    EXPECT_EQ(ReadCookFile(retained / "Current.json"), "next");
    const std::array<std::string_view, 2> names{"Deep/member.txt", "Current.json"};
    EXPECT_TRUE(fixed->MatchFiles(names));
#ifndef _WIN32
    EXPECT_FALSE(fs::exists(root / "Deep"));
    EXPECT_FALSE(fs::exists(root / "Current.json"));
#endif
}

TEST_F(StageManifest, RevalidatesBeforeWritingDescriptor)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto request = BatchRequest(workspace, "stale-input");
    bool reached{};
    const auto cooked = CookForStage(request.Cook,
                                     [&](const StageView& view) -> ddc::Result<void>
                                     {
                                         reached = true;
                                         workspace.Write("Scenes/origin.scene", " \n" + std::string{kEmptyScene});
                                         const auto receipt = PrepareBatch(view, request);
                                         EXPECT_FALSE(receipt);
                                         return receipt ? ddc::Result<void>{} : std::unexpected(receipt.error());
                                     });
    EXPECT_TRUE(reached);
    EXPECT_FALSE(cooked);
    const auto batch = request.WorkRoot / "Batches" / request.Batch;
    EXPECT_TRUE(fs::is_directory(batch / "Payload"));
    EXPECT_FALSE(fs::exists(batch / "deployment.json.tmp"));
    EXPECT_FALSE(fs::exists(batch / kDeploymentManifestName));
}

TEST_F(StageManifest, WideInventoryUsesBoundedDirectoryHandles)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const auto root = TestRoot() / "Inventory";
    constexpr std::size_t kSiblings = 128;
    std::array<std::string, kSiblings> files;
    std::array<std::string_view, kSiblings> names;
    for (std::size_t index{}; index < kSiblings; ++index)
    {
        auto& file = files.at(index);
        file = "Shared/Folder-" + std::to_string(index) + "/Nested/member.txt";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / file, "payload"));
        names.at(index) = file;
    }
    const auto directory = StageDirectory::Open(root);
    ASSERT_TRUE(directory) << Explain(directory.error());

#ifndef _WIN32
    // CTest 为此用例启动独立进程。只在待测操作期间降低软上限。
    rlimit original{};
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &original), 0);
    auto bounded = original;
    constexpr rlim_t kHandleBudget = 64;
    bounded.rlim_cur = std::min(original.rlim_cur, kHandleBudget);
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &bounded), 0);
#endif
    const auto matched = directory->MatchFiles(names);
#ifndef _WIN32
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &original), 0);
#endif
    EXPECT_TRUE(matched) << Explain(matched.error());
}

TEST_F(StageManifest, SameOutputDifferentInputs)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = BatchRequest(workspace, "first");
    const auto firstReceipt = RunBatch(request);
    ASSERT_TRUE(firstReceipt) << Explain(firstReceipt.error());
    const auto firstBatch = OpenBatch(*firstReceipt, request.Identity, request.Batch);
    ASSERT_TRUE(firstBatch) << Explain(firstBatch.error());

    workspace.Write("Scenes/origin.scene", " \n" + std::string{kEmptyScene});
    request.Batch = "edited";
    const auto editedReceipt = RunBatch(request);
    ASSERT_TRUE(editedReceipt) << Explain(editedReceipt.error());
    const auto editedBatch = OpenBatch(*editedReceipt, request.Identity, request.Batch);
    ASSERT_TRUE(editedBatch) << Explain(editedBatch.error());
    const auto& first = firstBatch->Manifest;
    const auto& edited = editedBatch->Manifest;
    EXPECT_EQ(first.CatalogHashes, edited.CatalogHashes);
    EXPECT_NE(first.InputManifestHash, edited.InputManifestHash);
    EXPECT_NE(first.Batch, edited.Batch);

    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(request.Cook.Scan.Cache.Directory));
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(request.Cook.BuildRoot / "DerivedDataCache"));
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(request.WorkRoot / "InputManifests"));
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(workspace.Assets()));
    const bool canReadAfterCacheRemoval = OpenBatch(*firstReceipt, request.Identity, first.Batch).has_value() &&
                                          OpenBatch(*editedReceipt, request.Identity, edited.Batch).has_value();
    EXPECT_TRUE(canReadAfterCacheRemoval);
    EXPECT_FALSE(firstBatch->Payload.Read("deployment.json", 4096));
    EXPECT_FALSE(firstBatch->Payload.Read("manifest.json", 4096));
}

TEST_F(StageManifest, DesktopBindsSeparateDomainsAndExplicitSupport)
{
    ASSERT_NO_FATAL_FAILURE(RemoveFixtureDirectory(TestRoot()));
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = BatchRequest(workspace, "desktop-9");
    request.Layout = deployment::Layout::kDesktop;
    auto engineScene = std::string{kEmptyScene};
    const auto start = engineScene.find("1000");
    ASSERT_NE(start, std::string::npos);
    engineScene.replace(start, 4, "2000");
    WriteAssetFixture(request.Cook.EngineRoot / "Assets/engine.scene", engineScene);
    const std::array roots{kWorld, ProductId{.Asset = {.Low = 0x2000}}};
    request.Cook.Selection.Roots = roots;
    const auto original = TestRoot() / "shaders/cover.vert";
    WriteAssetFixture(original, "shader");
    request.SupportFiles.push_back(
        {.Source = original, .Owner = "Project", .Category = MemberCategory::kShader, .Path = "Shaders/cover.vert"});
    request.SupportFiles.push_back({
        .Source = original,
        .Owner = "Project",
        .Category = MemberCategory::kConfig,
        .Path = "Native/resource",
        .Native = true,
    });

    const auto receipt = RunBatch(request);
    ASSERT_TRUE(receipt) << Explain(receipt.error());
    const auto opened = OpenBatch(*receipt, request.Identity, request.Batch);
    ASSERT_TRUE(opened) << Explain(opened.error());
    ASSERT_EQ(opened->Entry.Catalogs.size(), 2U);
    EXPECT_EQ(opened->Entry.Root, "Versions/desktop-9/CompiledAssets");
    EXPECT_EQ(opened->Entry.Catalogs.front().Path, "Domains/0/Catalog.json");
    EXPECT_NE(opened->Manifest.CatalogSetHash, opened->Entry.Catalogs.front().Sha256);
    EXPECT_TRUE(opened->Payload.Read("Shaders/cover.vert", 6));
    EXPECT_TRUE(opened->Payload.Read("Native/resource", 6));
    EXPECT_FALSE(opened->Payload.Read("Current.json", 4096));
    const auto native = std::ranges::find(opened->Manifest.Members, "Native/resource", &DeploymentMember::Path);
    ASSERT_NE(native, opened->Manifest.Members.end());
    EXPECT_TRUE(native->Native);

    request.Batch = "collision";
    request.SupportFiles.back().Path = "shaders/other.vert";
    EXPECT_FALSE(RunBatch(request));
    EXPECT_FALSE(fs::exists(request.WorkRoot / "Batches" / request.Batch / kDeploymentManifestName));
}
} // namespace
} // namespace pg::build::test
