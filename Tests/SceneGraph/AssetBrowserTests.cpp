#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetBrowser.h>
#include <AssetEdits.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <EditorPanels.h>
#include <EditorPlatform.h>
#include <EditorPlay.h>
#include <EditorRuntime.h>
#include <SceneBuiltinSchema.h>
#include <SceneEditor.h>
#include <SceneWorkspace.h>
#include <Window.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::asset_tools::test
{
namespace
{
using Op = editor::AssetEditOperation;
using Decision = editor::AssetIdentityDecision;
using Outcome = editor::AssetEditOutcome;
constexpr std::string_view kPolicy = R"({
    "version":1,
    "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false},
              {"virtualPrefix":"/Engine","physicalRoot":"Engine","owner":"engine","readOnly":true}],
    "owners":[{"id":"game","domain":"Project"},{"id":"engine","domain":"Engine"}],
    "initialMappings":[],"cook":{"roots":[]},"cache":{"mode":"readWrite","analysisDirectory":"Cache"}
})";
constexpr std::string_view kPng{
    "\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x00\x01\x00\x00\x00\x01"
    "\x08\x04\x00\x00\x00\xb5\x1c\x0c\x02\x00\x00\x00\x0bIDAT\x78\xda\x63\x64\xf8"
    "\x0f\x00\x01\x05\x01\x01\x27\x18\xe3\x66\x00\x00\x00\x00IEND\xae\x42\x60\x82",
    68,
};
constexpr std::string_view kMeta =
    R"({"version":1,"asset":"00000000000000000000000000007000","importer":"BaseColorTexture","settings":{}})";

class AssetBrowser : public AssetWorkspace
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const auto& project = WorkspaceRoot();
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Engine/door.png", kPng));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Engine/door.png.meta", kMeta));
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000001'\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "AssetStage.json", kPolicy));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Assets/Materials/keep.txt", "keep"));
        ASSERT_TRUE(Workspace.BindAssetEditHost(project));
    }
    void Refresh()
    {
        const auto project =
            ReadAuthorProject(WorkspaceRoot() / "Project.toml", WorkspaceRoot() / "AssetStage.json", "Windows");
        ASSERT_TRUE(project) << project.error().Reason;
        ASSERT_TRUE(Index.RefreshAuthor(*project));
    }
    [[nodiscard]] fs::path Root() const { return WorkspaceRoot() / "Assets"; }
    [[nodiscard]] editor::EditorAssetIndex& Assets() { return Index; }
    [[nodiscard]] editor::SceneWorkspace& Documents() { return Workspace; }
    void Pump(editor::AssetBrowser& browser) { browser.Pump(Index, Workspace); }

private:
    editor::EditorAssetIndex Index;
    editor::SceneWorkspace Workspace{scene::BuiltinSceneSchema()};
};

TEST_F(AssetBrowser, Batch500)
{
    std::vector<editor::AssetEdit> edits;
    for (unsigned i = 0; i < 500; ++i)
    {
        const auto filename = std::to_string(i) + ".png";
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / filename, kPng));
        edits.push_back(
            {.Operation = Op::kImport, .Decision = Decision::kNew, .Source = "/Game/" + filename, .Target = {}});
    }
    AssetTree before;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), before));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    editor::AssetBrowser browser;
    browser.Queue(edits);
    edits.clear();
    Pump(browser);
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), after));
    EXPECT_EQ(after, before);
    const auto start = std::chrono::steady_clock::now();
    browser.Confirm();
    for (unsigned i = 0; i < 37; ++i)
    {
        const auto epoch = Assets().Epoch();
        Pump(browser);
        ASSERT_GT(Assets().Epoch(), epoch) << i;
        ASSERT_EQ(browser.Results().size(), i + 1);
    }
    RecordProperty(
        "pump37Ms",
        std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count()));
    browser.Cancel();
    browser.Confirm();
    Pump(browser);
    const auto results = browser.Results();
    const auto committed = std::ranges::count(results, Outcome::kCommitted, &editor::AssetEditResult::Outcome);
    const auto cancelled = std::ranges::count(results, Outcome::kCancelled, &editor::AssetEditResult::Outcome);
    EXPECT_EQ(committed, 37U);
    EXPECT_EQ(cancelled, 463U);
    EXPECT_EQ(results.size(), 500U);
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), after));
    EXPECT_EQ(after.size(), before.size() + 37U);
    EXPECT_TRUE(after.contains("Assets/36.png.meta"));
    EXPECT_FALSE(after.contains("Assets/37.png.meta"));
}

TEST_F(AssetBrowser, SameName)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "Door.png", kPng));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(Root() / "Door.png.meta", R"({"version":1,"asset":"00000000000000000000000000007002",
        "tags":["Environment.Building"],"importer":"BaseColorTexture","preset":"00000000000000000000000000007001",
        "settings":{"maxSize":1024},"platforms":{"Windows":{"maxSize":512}}})"));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(Root() / "Textures.importpreset", R"({"version":1,"asset":"00000000000000000000000000007001",
        "importer":"BaseColorTexture","settings":{"maxSize":4096},"platforms":{"Windows":{"maxSize":2048}}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "bad.material", "{"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    editor::AssetQuery query;
    query.Name = "Door.png";
    EXPECT_EQ(Assets().SearchAuthor(query).size(), 2U);
    query.Id = AssetId{.Low = 0x7002};
    const auto rows = Assets().SearchAuthor(query);
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(rows.front().Key, "/Game/door.png");
    query.Kind = AssetKind::kTexture;
    query.Status = AssetStatus::kValid;
    query.Domain = AssetDomain::kProject;
    query.Tag = "Environment.Building";
    EXPECT_EQ(Assets().SearchAuthor(query).size(), 1U);
    query.Domain = AssetDomain::kEngine;
    EXPECT_TRUE(Assets().SearchAuthor(query).empty());
    query = {};
    query.Name = "bad";
    query.Status = AssetStatus::kInvalid;
    const auto bad = Assets().SearchAuthor(query);
    ASSERT_EQ(bad.size(), 1U);
    ASSERT_FALSE(bad.front().Issues.empty());
    EXPECT_FALSE(bad.front().Issues.front().Reason.empty());
    EXPECT_TRUE(Assets().Disk().Snapshot->FindProduct({.Asset = {.Low = 0x7001}}).empty());
    auto request = Assets().Author()->Scan();
    request.Cache.Access = AssetCacheAccess::kBuildToolWrite;
    AssetRegistry writer;
    ASSERT_EQ(writer.Refresh(request).Cache.Write, AssetCacheWrite::kWritten);
    ASSERT_NO_FATAL_FAILURE(Refresh());
    EXPECT_TRUE(std::ranges::contains(Assets().Disk().Cache.HitKeys, "/Game/door.png"));
    query = {};
    query.Id = AssetId{.Low = 0x7002};
    const auto warm = Assets().SearchAuthor(query);
    ASSERT_EQ(warm.size(), 1U);
    EXPECT_TRUE(std::ranges::equal(
        rows.front().SettingsTrace, warm.front().SettingsTrace, [](const auto& a, const auto& b)
        { return a.Key == b.Key && a.Location == b.Location && a.Layer == b.Layer && a.Value == b.Value; }));
    const auto& row = rows.front();
    ASSERT_TRUE(row.EffectiveSettings.MaxSize);
    EXPECT_EQ(row.EffectiveSettings.MaxSize.value_or(TextureSizeSetting{}).Value, 512U);
    const auto& trace = row.SettingsTrace;
    ASSERT_GE(trace.size(), 4U);
    EXPECT_EQ(trace.at(trace.size() - 4).Key, "/Game/textures.importpreset");
    EXPECT_EQ(trace.at(trace.size() - 4).Value, 4096U);
    EXPECT_EQ(trace.at(trace.size() - 3).Layer, SettingLayer::kPresetTarget);
    EXPECT_EQ(trace.at(trace.size() - 3).Value, 2048U);
    EXPECT_EQ(trace.at(trace.size() - 2).Value, 1024U);
    EXPECT_EQ(trace.back().Location, "/platforms/Windows/maxSize");
}

TEST_F(AssetBrowser, CreateMaterial)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "door.png", kPng));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    const std::array imports{
        editor::AssetEdit{
            .Operation = Op::kImport,
            .Decision = Decision::kNew,
            .Source = "/Game/door.png",
            .Target = {},
        },
    };
    editor::AssetBrowser browser;
    browser.Queue(imports);
    browser.Confirm();
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 1U);
    ASSERT_EQ(browser.Results().front().Outcome, Outcome::kCommitted);
    const ProductId texture{.Asset = browser.Results().front().Id};
    const auto textureId = FormatAssetId(texture.Asset);
    constexpr std::string_view kKey = "/Game/Materials/door.material";
    const auto plan = editor::PlanBaseColorMaterial(Assets(), Documents(), texture, kKey);
    ASSERT_TRUE(plan);
    ASSERT_TRUE(editor::ApplyAssetEdit(Assets(), Documents(), *plan));
    std::ifstream input(Root() / "Materials/door.material");
    const auto doc = nlohmann::json::parse(input, nullptr, false);
    ASSERT_TRUE(doc.is_object());
    const auto materialId = FormatAssetId(plan->Id());
    EXPECT_EQ(doc.at("version"), 1);
    EXPECT_EQ(doc.at("baseColorTexture"), textureId);
    EXPECT_EQ(doc.at("asset"), materialId);
    EXPECT_NE(materialId, textureId);
    EXPECT_FALSE(editor::PlanBaseColorMaterial(Assets(), Documents(), texture, kKey));
    constexpr std::string_view kOther = "/Game/Materials/other.material";
    EXPECT_FALSE(editor::PlanBaseColorMaterial(Assets(), Documents(), {.Asset = plan->Id()}, kOther));
    EXPECT_FALSE(editor::PlanBaseColorMaterial(Assets(), Documents(), {.Asset = texture.Asset, .SubId = 1}, kOther));
    EXPECT_FALSE(editor::PlanBaseColorMaterial(Assets(), Documents(), {.Asset = {.Low = 0x7000}}, kOther));
    EXPECT_FALSE(editor::PlanBaseColorMaterial(Assets(), Documents(), texture, "/Engine/other.material"));
}

TEST_F(AssetBrowser, RetryAndRecover)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "door.png", kPng));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    const std::array imports{
        editor::AssetEdit{
            .Operation = Op::kImport,
            .Decision = Decision::kNew,
            .Source = "/Game/door.png",
            .Target = {},
        },
    };
    editor::AssetBrowser browser;
    browser.Queue(imports);
    browser.Cancel();
    browser.Queue(imports);
    browser.Confirm();
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 1U);
    const auto id = browser.Results().front().Id;
    ASSERT_TRUE(id.IsValid());
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_NO_FATAL_FAILURE(Refresh());
    browser.Queue(imports);
    browser.Confirm();
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 1U);
    EXPECT_EQ(browser.Results().front().Outcome, Outcome::kFailed);
    EXPECT_FALSE(browser.Results().front().Reason.empty());
    EXPECT_EQ(Assets().PreviousIdentity("/Game/door.png"), id);
    std::error_code error;
    fs::rename(Root() / "door.png.meta", WorkspaceRoot() / "saved.meta", error);
    ASSERT_FALSE(error);
    ASSERT_NO_FATAL_FAILURE(Refresh());
    editor::AssetQuery query;
    query.Domain = AssetDomain::kProject;
    const auto rows = Assets().SearchAuthor(query);
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(rows.front().Previous, id);
    browser.Queue(imports);
    browser.Confirm();
    Pump(browser);
    EXPECT_EQ(browser.Results().front().Outcome, Outcome::kFailed);
    const std::array restore{
        editor::AssetEdit{
            .Operation = Op::kImport,
            .Decision = Decision::kRestore,
            .Source = "/Game/door.png",
            .Target = {},
            .External = WorkspaceRoot() / "saved.meta",
            .Expected = id,
        },
    };
    browser.Queue(restore);
    browser.Confirm();
    Pump(browser);
    EXPECT_EQ(browser.Results().front().Outcome, Outcome::kCommitted);
    EXPECT_EQ(Assets().PreviousIdentity("/Game/door.png"), id);
}

TEST_F(AssetBrowser, ReviewChanges)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "one.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "two.png", kPng));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    const std::array imports{
        editor::AssetEdit{
            .Operation = Op::kImport,
            .Decision = Decision::kNew,
            .Source = "/Game/one.png",
            .Target = {},
        },
        editor::AssetEdit{
            .Operation = Op::kImport,
            .Decision = Decision::kNew,
            .Source = "/Game/two.png",
            .Target = {},
        },
    };
    editor::AssetBrowser browser;
    browser.Queue(imports, Assets());
    browser.Confirm();
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 1U);
    ASSERT_EQ(browser.Results().front().Outcome, Outcome::kCommitted);
    const auto id = browser.Results().front().Id;
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "two.png", "replacement"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 2U);
    EXPECT_EQ(browser.Results().back().Outcome, Outcome::kFailed);
    EXPECT_FALSE(fs::exists(Root() / "two.png.meta"));
    std::error_code error;
    ASSERT_TRUE(fs::remove(Root() / "two.png", error));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_TRUE(
        Documents().BindAssetEditHost(WorkspaceRoot(), {}, {{.Key = "/Game/one.png", .Location = "/Test/path"}}));
    const std::array move{
        editor::AssetEdit{
            .Operation = Op::kMove,
            .Source = "/Game/one.png",
            .Target = "/Game/moved.png",
            .Expected = id,
        },
    };
    browser.Queue(move, Assets());
    browser.Confirm();
    Pump(browser);
    EXPECT_TRUE(browser.Results().empty());
    ASSERT_EQ(browser.PathUses().size(), 1U);
    EXPECT_FALSE(browser.ConfirmPaths({}));
    browser.Confirm();
    Pump(browser);
    EXPECT_FALSE(fs::exists(Root() / "moved.png"));
    ASSERT_TRUE(browser.ConfirmPaths(browser.PathUses()));
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 1U);
    EXPECT_EQ(browser.Results().front().Outcome, Outcome::kCommitted);
    EXPECT_TRUE(fs::exists(Root() / "moved.png"));
}

TEST_F(AssetBrowser, RepairAndDeleteWithoutScene)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "door.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "door.png.meta", kMeta));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    editor::AssetQuery conflicts;
    conflicts.Status = AssetStatus::kConflict;
    conflicts.Domain = AssetDomain::kProject;
    const auto rows = Assets().SearchAuthor(conflicts);
    ASSERT_EQ(rows.size(), 1U);
    const auto& copy = rows.front();
    editor::AssetBrowser browser;
    const auto apply = [&](Op operation, AssetId id)
    {
        const editor::AssetEdit edit{.Operation = operation, .Source = copy.Key, .Target = {}, .Expected = id};
        browser.Queue(std::span{&edit, 1U}, Assets());
        browser.Confirm();
        Pump(browser);
        ASSERT_EQ(browser.Results().size(), 1U);
        ASSERT_EQ(browser.Results().front().Outcome, Outcome::kCommitted) << browser.Results().front().Reason;
    };
    ASSERT_NO_FATAL_FAILURE(apply(Op::kRepairCopy, copy.Id));
    const auto assigned = browser.Results().front().Id;
    ASSERT_NE(assigned, copy.Id);
    EXPECT_TRUE(Assets().SearchAuthor(conflicts).empty());
    ASSERT_NO_FATAL_FAILURE(apply(Op::kDelete, assigned));
    EXPECT_FALSE(fs::exists(Root() / "door.png"));
    EXPECT_FALSE(fs::exists(Root() / "door.png.meta"));
    EXPECT_EQ(Assets().PreviousIdentity("/Engine/door.png"), copy.Id);
}

TEST_F(AssetBrowser, SelectionFollowsIdentity)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "original.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        Root() / "original.png.meta",
        R"({"version":1,"asset":"00000000000000000000000000008000","importer":"BaseColorTexture","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    editor::AssetSelection selection{.Key = "/Game/original.png", .Id = {.Low = 0x8000}};
    const editor::AssetEdit move{
        .Operation = Op::kMove,
        .Source = selection.Key,
        .Target = "/Game/moved.png",
        .Expected = selection.Id,
    };
    editor::AssetBrowser browser;
    browser.Queue(std::span{&move, 1U}, Assets());
    browser.Confirm();
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 1U);
    ASSERT_EQ(browser.Results().front().Outcome, Outcome::kCommitted);
    selection.Refresh(Assets());
    EXPECT_EQ(selection.Key, "/Game/moved.png");
    EXPECT_EQ(selection.Id, move.Expected);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        Root() / "moved.png.meta",
        R"({"version":1,"asset":"00000000000000000000000000009000","importer":"BaseColorTexture","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    ASSERT_EQ(Assets().PreviousIdentity("/Game/moved.png").Low, 0x9000U);
    selection.Refresh(Assets());
    EXPECT_TRUE(selection.Key.empty());
    EXPECT_FALSE(selection.Id.IsValid());
}

TEST_F(AssetBrowser, MixedDecisions)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "new.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "restore.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "pair.png", kPng));
    const auto backup = WorkspaceRoot() / "saved.meta";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        backup,
        R"({"version":1,"asset":"00000000000000000000000000008000","importer":"BaseColorTexture","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    editor::AssetBrowser browser;
    const std::array unknown{
        editor::AssetEdit{.Source = "/Game/new.png", .Target = {}},
        editor::AssetEdit{.Source = "/Game/restore.png", .Target = {}},
    };
    browser.Queue(unknown, Assets());
    const auto decide = [&](const editor::AssetEdit& edit) { browser.Queue(std::span{&edit, 1U}, Assets()); };
    decide({.Decision = Decision::kPair, .Source = "/Game/pair.png", .Target = {}, .Expected = {.Low = 0x9000}});
    ASSERT_EQ(browser.Pending().size(), 3U);
    browser.Confirm();
    Pump(browser);
    EXPECT_TRUE(browser.AwaitingConfirmation());
    EXPECT_TRUE(browser.Results().empty());
    decide({.Decision = Decision::kNew, .Source = "/Game/new.png", .Target = {}});
    decide({
        .Decision = Decision::kRestore,
        .Source = "/Game/restore.png",
        .Target = {},
        .External = backup,
        .Expected = {.Low = 0x8000},
    });
    browser.Queue(unknown, Assets());
    ASSERT_EQ(browser.Pending().size(), 3U);
    Pump(browser);
    EXPECT_FALSE(fs::exists(Root() / "new.png.meta"));
    browser.Confirm();
    Pump(browser);
    Pump(browser);
    Pump(browser);
    ASSERT_EQ(browser.Results().size(), 3U);
    for (const auto& result : browser.Results())
    {
        EXPECT_EQ(result.Outcome, Outcome::kCommitted) << result.Reason;
    }
    EXPECT_TRUE(Assets().PreviousIdentity("/Game/new.png").IsValid());
    EXPECT_EQ(Assets().PreviousIdentity("/Game/restore.png").Low, 0x8000U);
    EXPECT_EQ(Assets().PreviousIdentity("/Game/pair.png").Low, 0x9000U);
}

TEST_F(AssetBrowser, DistinctRejections)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "taken.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "restore.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "source.png", kPng));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "wrong.meta", kMeta));
    ASSERT_NO_FATAL_FAILURE(Refresh());
    const std::array entries{
        editor::AssetEdit{
            .Decision = Decision::kNew,
            .Source = {},
            .Target = "/Game/taken.png",
            .External = WorkspaceRoot() / "source.png",
        },
        editor::AssetEdit{
            .Decision = Decision::kRestore,
            .Source = "/Game/restore.png",
            .Target = {},
            .External = WorkspaceRoot() / "wrong.meta",
            .Expected = {.Low = 0x9900},
        },
    };
    editor::AssetBrowser browser;
    browser.Queue(entries, Assets());
    browser.Confirm();
    Pump(browser);
    Pump(browser);
    const auto results = browser.Results();
    ASSERT_EQ(results.size(), 2U);
    EXPECT_EQ(results.front().Outcome, Outcome::kFailed);
    EXPECT_EQ(results.back().Outcome, Outcome::kFailed);
    EXPECT_TRUE(results.front().Reason.contains("occupied")) << results.front().Reason;
    EXPECT_TRUE(results.back().Reason.contains("ID mismatch")) << results.back().Reason;
    EXPECT_FALSE(fs::exists(Root() / "taken.png.meta"));
    EXPECT_FALSE(fs::exists(Root() / "restore.png.meta"));
}

TEST_F(AssetBrowser, NoPolicyDoesNotDiscoverLooseDocuments)
{
    const auto projectRoot = WorkspaceRoot() / "NoAssets";
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(projectRoot / "Project.toml", "[project]\nid='00000000000000000000000000000011'\n"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        projectRoot / "Assets/unmounted.scene",
        R"({"version":2,"kind":"scene","asset":"00000000000000000000000000000002","nodes":[],"placements":[],"overrides":[]})"));
    editor::EditorProject project{};
    project.Directory = projectRoot;
    editor::EditorPanels panels;
    editor::RefreshEditorAssets(project, Assets(), panels);
    EXPECT_EQ(Assets().Author(), nullptr);
    EXPECT_FALSE(Assets().Disk().Snapshot);
    EXPECT_FALSE(Assets().Disk().Stale);
    EXPECT_TRUE(Assets().Entries().empty());
    EXPECT_FALSE(fs::exists(projectRoot / "AssetStage.json"));
}

TEST_F(AssetBrowser, RefreshWithKeyboardFocus)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(Root() / "door.png", kPng));
    editor::EditorProject project{};
    project.Directory = WorkspaceRoot();
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorPanels panels;
    editor::RefreshEditorAssets(project, Assets(), panels);
    ASSERT_NE(Assets().Author(), nullptr);
    const auto frame = [&]
    {
        platform.NewFrame({.Content = {.Width = 1120, .Height = 720}, .Framebuffer = {.Width = 1120, .Height = 720}},
                          0.016F);
        panels.Draw(Assets(), nullptr, {}, editor::EditorPlay::State::kEditing, false, &Documents());
        ImGui::Render();
    };
    frame();
    frame();
    auto* panel = ImGui::FindWindowByName("Assets");
    ASSERT_NE(panel, nullptr);
    const auto start = panel->DC.CursorStartPos;
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(start.x + 10.F, start.y + (ImGui::GetFrameHeight() * 0.5F));
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    const auto id = panel->GetID("##AssetSearch");
    ASSERT_EQ(ImGui::GetActiveID(), id);
    io.AddInputCharactersUTF8("door");
    frame();
    editor::RefreshEditorAssets(project, Assets(), panels);
    frame();
    EXPECT_EQ(ImGui::GetActiveID(), id);
    ASSERT_NE(ImGui::GetInputTextState(id), nullptr);
    EXPECT_STREQ(ImGui::GetInputTextState(id)->TextA.Data, "door");
    project.AuthorPolicy = "broken.json";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "broken.json", "{"));
    editor::RefreshEditorAssets(project, Assets(), panels);
    EXPECT_TRUE(Assets().Disk().Stale);
    EXPECT_NE(Assets().Author(), nullptr);
}
} // namespace
} // namespace pg::asset_tools::test
