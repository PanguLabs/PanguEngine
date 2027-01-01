#include "EditorInput.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorRouter.h"
#include "PlayInputFixture.h"

#include <EditorAssetIndex.h>
#include <EditorPlay.h>
#include <InputEvent.h>
#include <ModuleIdentity.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneEditor.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <ScopeAccess.h>
#include <Window.h>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <imgui.h>
#include <memory>
#include <system_error>
#include <utility>

namespace pg::input::test::play_fixture
{
namespace
{
struct MacEditor : PlayInput
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(PlayInput::SetUp());
        ASSERT_TRUE(Platform.Open(Window, {}));
        ASSERT_TRUE(Assets.RefreshAuthor(*Index.Author()));
        Documents = std::make_unique<editor::SceneDocumentSession>(Host, Assets, Project.Directory,
                                                                   BuiltinSceneSchema(), module::ModuleId{});
        ASSERT_EQ(Documents->OpenScene("/Game/test.scene", editor::DirtyChoice::kAsk).State,
                  editor::EditorOpenState::kOpened);
    }

    void TearDown() override
    {
        if (Documents)
        {
            if (auto* scene = Documents->Play())
            {
                EXPECT_TRUE(Play.FinishStop(*scene, Operation));
            }
            EXPECT_TRUE(Documents->Close());
        }
        PlayInput::TearDown();
    }

public:
    void Dispatch(EventPayload payload, editor::UiHit hit)
    {
        ASSERT_TRUE(
            Router.Dispatch(Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = std::move(payload)}, hit));
    }

    void PressInteract(editor::UiHit hit)
    {
        Dispatch(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true}, hit);
        Dispatch(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}}, hit);
    }

    void MarkUnsaved()
    {
        ASSERT_TRUE(Documents->Workspace()->Apply(
            {.Document = kRoot,
             .Operations = {{.Document = kRoot,
                             .Change = editor::RestoreNode{
                                 .Node = {.Id = {.Low = 3}, .Name = "Unsaved", .Parent = {}, .Components = {}}}}}}));
    }

    window::Window Window;
    editor::EditorPlatform Platform;
    editor::EditorAssetIndex Assets;
    std::unique_ptr<editor::SceneDocumentSession> Documents;
    editor::EditorRouter Router{Desktop, Platform, Play};
};

TEST_F(MacEditor, FocusTransfer)
{
    using editor::InputFocus;
    using editor::UiHit;

    editor::EditorPanels panels;
    const auto draw = [&]
    {
        Platform.NewFrame(
            {.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = 1200, .Height = 800}, .Scale = 2.F},
            0.016F);
        static_cast<void>(panels.Draw(Assets, &*Documents, {}, Play.Play().Mode()));
        ImGui::Render();
    };
    ASSERT_FALSE(Documents->Workspace()->IsDirty(kRoot));
    draw();
    const auto& io = ImGui::GetIO();
    EXPECT_TRUE(io.ConfigMacOSXBehaviors);
    EXPECT_FLOAT_EQ(io.DisplaySize.x, 600.F);
    EXPECT_FLOAT_EQ(io.DisplaySize.y, 400.F);
    EXPECT_FLOAT_EQ(io.DisplayFramebufferScale.x, 2.F);
    EXPECT_FLOAT_EQ(io.DisplayFramebufferScale.y, 2.F);
    if (io.Fonts->Sources.Size == 1)
    {
        std::error_code error;
        EXPECT_FALSE(std::filesystem::is_regular_file("/System/Library/Fonts/PingFang.ttc", error));
        EXPECT_TRUE(Platform.Diagnostic().contains("未找到中文字体"));
    }
    else
    {
        ASSERT_EQ(io.Fonts->Sources.Size, 2);
        EXPECT_NE(ImGui::GetFont()->GetFontBaked(ImGui::GetFontSize())->FindGlyphNoFallback(U'中'), nullptr);
        RecordProperty("ChineseFontFace", static_cast<int>(io.Fonts->Sources.back().FontNo));
    }
    MarkUnsaved();
    ASSERT_TRUE(Documents->Workspace()->IsDirty(kRoot));
    Dispatch(KeyEvent{.Physical = PhysicalKey::kLeftGui, .Logical = {}, .Down = true}, UiHit::kEditor);
    Dispatch(KeyEvent{.Physical = PhysicalKey::kS, .Logical = {}, .Down = true}, UiHit::kEditor);
    draw();
    EXPECT_FALSE(Documents->Workspace()->IsDirty(kRoot));
    Dispatch(KeyEvent{.Physical = PhysicalKey::kS, .Logical = {}}, UiHit::kEditor);
    Dispatch(KeyEvent{.Physical = PhysicalKey::kLeftGui, .Logical = {}}, UiHit::kEditor);

    auto& scene = *Documents->Play();
    ASSERT_TRUE(Router.StartPlay(scene, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(scene, true, {}));
    ASSERT_EQ(Router.Focus(), InputFocus::kGame);
    PressInteract(UiHit::kScene);
    CheckStep(1, false, &scene);

    Dispatch(MouseButtonEvent{.Button = MouseButton::kLeft, .Down = true}, UiHit::kEditor);
    ASSERT_EQ(Router.Focus(), InputFocus::kEditor);
    Dispatch(MouseButtonEvent{.Button = MouseButton::kLeft}, UiHit::kScene);
    PressInteract(UiHit::kEditor);
    CheckStep(0, false, &scene);

    Dispatch(MouseButtonEvent{.Button = MouseButton::kLeft, .Down = true}, UiHit::kScene);
    ASSERT_EQ(Router.Focus(), InputFocus::kGame);
    Dispatch(MouseButtonEvent{.Button = MouseButton::kLeft}, UiHit::kEditor);
    Dispatch(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true, .ConsumedByIme = true}, UiHit::kScene);
    Dispatch(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .ConsumedByIme = true}, UiHit::kScene);
    CheckStep(0, false, &scene);
    PressInteract(UiHit::kScene);
    CheckStep(1, false, &scene);
}

TEST_F(MacEditor, CancelClose)
{
    MarkUnsaved();
    auto& scene = *Documents->Play();
    auto& play = Play.Play();
    ASSERT_TRUE(Router.StartPlay(scene, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(scene, true, {}));
    {
        const auto trial = scene.PlayWorld().TryBorrow();
        ASSERT_TRUE(trial);
        play.RequestClose(*Documents);
        play.RequestClose(*Documents);
        ASSERT_TRUE(play.ConfirmingClose());
        EXPECT_EQ(Router.Focus(), editor::InputFocus::kEditor);
        PressInteract(editor::UiHit::kEditor);
        EXPECT_EQ(Play.Step(scene, Now += std::chrono::seconds{1}), false);
        ASSERT_TRUE(play.ResolveNativeClose(*Documents, window::DialogChoice::kCancel));
        EXPECT_FALSE(play.ConfirmingClose());
        EXPECT_FALSE(play.Closing());
        EXPECT_TRUE(Documents->Workspace()->IsDirty(kRoot));
        const auto resumed = scene.PlayWorld().TryBorrow();
        ASSERT_TRUE(resumed);
        EXPECT_EQ(resumed->Get(), trial->Get());
    }
    EXPECT_EQ(Play.Step(scene, Now), false);
    CheckStep(0, false, &scene);

    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(scene, Operation));
    EXPECT_FALSE(scene.HasPlay());
    EXPECT_EQ(play.Mode(), editor::EditorPlay::State::kEditing);
    EXPECT_TRUE(scene.PreviewReport().World.IsValid());
}

TEST_F(MacEditor, SaveFailure)
{
    MarkUnsaved();
    auto& scene = *Documents->Play();
    auto& play = Play.Play();
    ASSERT_TRUE(Router.StartPlay(scene, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(scene, true, {}));
    play.RequestClose(*Documents);
    ASSERT_TRUE(play.ConfirmingClose());

    const auto assets = Project.Directory / "Assets";
    const auto offline = Project.Directory / "Offline";
    std::error_code error;
    std::filesystem::rename(assets, offline, error);
    ASSERT_FALSE(error) << error.message();
    const auto saved = play.ResolveNativeClose(*Documents, window::DialogChoice::kSave);
    std::filesystem::rename(offline, assets, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_FALSE(saved);
    EXPECT_FALSE(play.Closing());
    EXPECT_FALSE(play.ConfirmingClose());
    EXPECT_TRUE(scene.HasPlay());
    EXPECT_TRUE(Documents->Workspace()->IsDirty(kRoot));
    EXPECT_EQ(Play.Step(scene, Now += std::chrono::seconds{1}), false);
    CheckStep(0, false, &scene);

    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(scene, Operation));
    ASSERT_TRUE(Documents->Workspace()->Undo());
    EXPECT_FALSE(Documents->Workspace()->IsDirty(kRoot));
    EXPECT_EQ(play.Mode(), editor::EditorPlay::State::kEditing);
}
} // namespace
} // namespace pg::input::test::play_fixture
