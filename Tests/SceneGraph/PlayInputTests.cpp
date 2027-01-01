#include "AssetRegistryFixture.h"
#include "PlayInputFixture.h"
#include <DesktopInput.h>
#include <EditorAssetIndex.h>
#include <EditorPlay.h>
#include <InputAssets.h>
#include <InputEvent.h>
#include <InputManifest.h>
#include <InputMapping.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneGraph.h>
#include <SceneWorkspace.h>
#include <WindowRequests.h>
#include <chrono>
#include <cstddef>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace pg::input::test::play_fixture
{
namespace
{
TEST(PlayInputSource, ValidatesDocument)
{
    using asset_tools::test::kInputDocument;
    using asset_tools::test::ReplaceFixtureValue;
    MappingId id;
    id.Bytes.at(14) = 0x30;
    InputManifest manifest{
        .Mappings = {{.Id = id, .Path = "Game/door.input"}},
        .InitialMappings = {{.Id = id, .Priority = -1}},
    };
    std::string diagnostic;
    std::string source(kInputDocument);
    const auto load = [&]
    {
        return LoadSources(
            manifest,
            [&](std::string_view) -> pg::Result<std::vector<std::byte>>
            {
                const auto bytes = std::as_bytes(std::span{source});
                return std::vector<std::byte>(bytes.begin(), bytes.end());
            },
            diagnostic);
    };
    ASSERT_TRUE(load()) << diagnostic;
    source = ReplaceFixtureValue(kInputDocument, "3000", "3001");
    EXPECT_FALSE(load());
    EXPECT_TRUE(diagnostic.contains("Game/door.input"));
    source = ReplaceFixtureValue(kInputDocument, R"("version":2)", R"("version":2,"version":2)");
    EXPECT_FALSE(load());
    source = kInputDocument;
    manifest.InitialMappings.push_back({.Id = id});
    EXPECT_FALSE(load());
}

TEST_F(PlayInput, ReloadAndFailure)
{
    Write("extra.input", "Invalid");
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(Workspace.Apply(
        {.Document = kRoot,
         .Operations = {{.Document = kRoot,
                         .Change = editor::RestoreNode{
                             .Node = {.Id = {.Low = 3}, .Name = "Unsaved", .Parent = {}, .Components = {}}}}}}));
    ASSERT_TRUE(Session.RefreshPreview(Report));
    const auto preview = Report.World;
    const ResolvedTarget unsaved{.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 3}}};
    const auto entity = Session.FindPreview(unsaved);
    ASSERT_TRUE(entity);
    EXPECT_FALSE(Play.Start(Session, Report, Now));
    EXPECT_FALSE(Session.HasPlay());
    EXPECT_EQ(Session.PreviewReport().World, preview);
    EXPECT_TRUE(Workspace.IsDirty(kRoot));
    EXPECT_EQ(Session.FindPreview(unsaved), entity);
    EXPECT_NE(Play.Diagnostic().find("extra.input"), std::string::npos);
    EXPECT_NE(Play.Diagnostic().find("bindings[0]"), std::string::npos);
    Write("extra.input", "F");
    ASSERT_TRUE(Play.Start(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    Write("door.input", "F");
    Send(PhysicalKey::kE, true);
    CheckStep(1, true);
    Send(PhysicalKey::kE, false);
    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(Session, Operation));
    ASSERT_TRUE(Play.Start(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    Send(PhysicalKey::kE, true);
    CheckStep(0, false);
    Send(PhysicalKey::kF, true);
    CheckStep(1, true);
}
TEST_F(PlayInput, UnknownInactiveAction)
{
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    Write("extra.input", "F", "game.unknown");
    EXPECT_FALSE(Play.Start(Session, Report, Now));
    EXPECT_FALSE(Session.HasPlay());
    EXPECT_TRUE(Play.Diagnostic().contains("extra.input"));
    EXPECT_TRUE(Play.Diagnostic().contains("bindings[0]"));
    EXPECT_TRUE(Play.Diagnostic().contains("game.unknown"));
}
TEST_F(PlayInput, CancelRestoresEditorFocus)
{
    editor::EditorAssetIndex assets;
    ASSERT_TRUE(assets.RefreshAuthor(*Index.Author()));
    editor::SceneDocumentSession documents(Host, assets, Project.Directory, BuiltinSceneSchema(), {});
    ASSERT_EQ(documents.OpenScene("/Game/test.scene", editor::DirtyChoice::kAsk).State,
              editor::EditorOpenState::kOpened);
    ASSERT_TRUE(documents.Workspace()->Apply(
        {.Document = kRoot,
         .Operations = {{.Document = kRoot,
                         .Change = editor::RestoreNode{
                             .Node = {.Id = {.Low = 3}, .Name = "Unsaved", .Parent = {}, .Components = {}}}}}}));
    auto& session = *documents.Play();
    ASSERT_TRUE(Play.Start(session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(session, true, {}));
    Send(PhysicalKey::kE, true);
    CheckStep(1, true, &session);
    Play.Play().RequestClose(documents);
    EXPECT_FALSE(Desktop.CanAdvance());
    EXPECT_EQ(Play.Step(session, Now += 1s), false);
    ASSERT_TRUE(Play.Play().ResolveClose(documents, editor::DirtyChoice::kCancel));
    EXPECT_TRUE(Desktop.CanAdvance());
    EXPECT_EQ(Play.Step(session, Now += 1s), false);
    Send(PhysicalKey::kE, false);
    Send(PhysicalKey::kE, true);
    CheckStep(0, false, &session);
    ASSERT_TRUE(Desktop.Focus(Play.Context()));
    CheckStep(0, false, &session);
    Play.Play().RequestClose(documents);
    const auto exit = Play.Requests().Submit(app::ExitGame{});
    ASSERT_TRUE(exit);
    ASSERT_TRUE(Play.Play().ProcessRequests());
    EXPECT_EQ(exit->State(), app::RequestState::kPending);
    ASSERT_TRUE(Play.Play().ResolveClose(documents, editor::DirtyChoice::kCancel));
    EXPECT_TRUE(session.HasPlay());
    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(session, Operation));
    EXPECT_TRUE(documents.Close());
}
TEST_F(PlayInput, MinimizedProcessesExitWithoutSimulation)
{
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(Play.Start(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    const auto capture = Play.Requests().Submit(app::SetMouseCapture{true});
    ASSERT_TRUE(capture);
    ASSERT_TRUE(Desktop.Suspend(app::detail::PauseReason::kMinimized, true));
    ASSERT_FALSE(Desktop.CanAdvance());
    const auto exit = Play.Requests().Submit(app::ExitGame{});
    ASSERT_TRUE(exit);
    ASSERT_TRUE(Play.Play().ProcessRequests());
    EXPECT_EQ(capture->State(), app::RequestState::kRejected);
    EXPECT_EQ(exit->State(), app::RequestState::kSucceeded);
    EXPECT_EQ(Play.Play().Mode(), editor::EditorPlay::State::kStopping);
    EXPECT_FALSE(Play.Play().Closing());
    ASSERT_TRUE(Play.FinishStop(Session, Operation));
    EXPECT_FALSE(Session.HasPlay());
}

TEST_F(PlayInput, StopBusyKeepsOwner)
{
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(Play.Start(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    const auto id = Play.Context();
    Send(PhysicalKey::kE, true);
    CheckStep(1, true);
    {
        const auto world = Session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        const auto ticket = Play.Requests().Submit(app::SetMouseCapture{true});
        ASSERT_TRUE(ticket);
        Play.RequestStop();
        EXPECT_EQ(ticket->State(), app::RequestState::kCanceled);
        EXPECT_FALSE(Play.FinishStop(Session, Operation));
        EXPECT_TRUE(Session.HasPlay());
        EXPECT_FALSE(Play.Start(Session, Report, Now));
        EXPECT_EQ(Play.Context(), id);
    }
    ASSERT_TRUE(Play.FinishStop(Session, Operation));
    EXPECT_FALSE(Desktop.System().BeginStep(id));
    ASSERT_TRUE(Play.Start(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    EXPECT_NE(Play.Context(), id);
    CheckStep(0, false);
    const auto exit = Play.Requests().Submit(app::ExitGame{});
    ASSERT_TRUE(exit);
    ASSERT_TRUE(Play.Step(Session, Now += 16ms));
    EXPECT_EQ(Play.Play().Mode(), editor::EditorPlay::State::kStopping);
    EXPECT_FALSE(Play.Play().Closing());
}
TEST_F(PlayInput, PartialWorldFailure)
{
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    const DocumentNode unresolved{
        .Id = {.Low = 4},
        .Name = "Missing",
        .Parent = {},
        .Components =
            {
                {
                    .Id = kSceneReferenceComponent,
                    .Fields =
                        {
                            {
                                .Id = kSceneRequiredReferenceField,
                                .Value =
                                    {
                                        .Type = kSceneEntityReferenceType,
                                        .Data =
                                            ReferenceValue{
                                                .Kind = ReferenceKind::kExternal,
                                                .Target = {},
                                                .ExternalBinding = "missing",
                                            },
                                    },
                            },
                        },
                },
            },
    };
    ASSERT_TRUE(Workspace.Apply(
        {.Document = kRoot, .Operations = {{.Document = kRoot, .Change = editor::RestoreNode{.Node = unresolved}}}}));
    EXPECT_FALSE(Play.Start(Session, Report, Now));
    EXPECT_TRUE(Report.World.IsValid());
    EXPECT_FALSE(Session.HasPlay());
    EXPECT_EQ(Play.Context(), 0U);
    ASSERT_TRUE(Workspace.Undo());
    EXPECT_TRUE(Play.Start(Session, Report, Now));
}
} // namespace
} // namespace pg::input::test::play_fixture
