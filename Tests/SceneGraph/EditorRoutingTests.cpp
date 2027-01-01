#include "../Input/InputFixture.h"
#include "AssetBrowser.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include "DesktopEvents.h"
#include "EditorInput.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorRouter.h"
#include "PlayInputFixture.h"
#include "WindowController.h"
#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <ModuleError.h>
#include <ModuleIdentity.h>
#include <PanguPlatform.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneWorkspace.h>
#include <Window.h>
#include <WindowTypes.h>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <utility>
namespace pg::input::test::play_fixture
{
namespace
{
using editor::InputFocus;
using editor::UiHit;
struct FailingDriver final : app::detail::WindowDriver
{
    pg::Status Apply(std::uint64_t /*token*/, const window::Control& /*control*/) override
    {
        if (std::exchange(FailNext, false))
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        return {};
    }
    [[nodiscard]] window::Metrics Current() const noexcept override { return {.Id = 1, .Focused = true}; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {.Relative = true}; }
    bool FailNext{};
};
struct EditorRouting : PlayInput
{
    FailingDriver FailureWindow;
};
Event Sample(EventPayload payload, DeviceId device = 1)
{
    return {.Timestamp = {}, .DeviceId = device, .WindowId = 1, .Payload = std::move(payload)};
}
void RenderInputFrame(editor::EditorPlatform& platform)
{
    platform.NewFrame({.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = 600, .Height = 400}}, 0.016F);
    ImGui::Render();
}
bool PhysicalControlDown()
{
    // ImGui 在 macOS 模式下交换物理 Control 与 Command 的内部标记。
    const auto& io = ImGui::GetIO();
    return PG_PLATFORM_MACOS ? io.KeySuper : io.KeyCtrl;
}
TEST_F(EditorRouting, FocusClickAndDrag)
{
    editor::EditorPlatform platform;
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(router.StartPlay(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    EXPECT_EQ(router.Focus(), InputFocus::kGame);
    const auto press = Sample(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true});
    ASSERT_TRUE(router.Dispatch(press, UiHit::kScene));
    CheckStep(1, true);
    const auto down = Sample(MouseButtonEvent{.Down = true});
    const auto up = Sample(MouseButtonEvent{});
    ASSERT_TRUE(router.Dispatch(down, UiHit::kEditor));
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    ASSERT_TRUE(router.Dispatch(Sample(MousePositionEvent{}), UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(up, UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(
        Sample(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true, .Repeat = true}), UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}}), UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(Sample(GamepadButtonEvent{.Down = true}), UiHit::kScene));
    CheckStep(0, false);
    for (const auto button :
         {MouseButton::kLeft, MouseButton::kRight, MouseButton::kMiddle, MouseButton::kBack, MouseButton::kForward})
    {
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Button = button, .Down = true}), UiHit::kScene));
        EXPECT_EQ(router.Focus(), InputFocus::kGame);
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Button = button}), UiHit::kEditor));
        auto result = Desktop.System().BeginStep(Play.Context());
        ASSERT_TRUE(result);
        const auto& step = *result;
        EXPECT_EQ(step.PressCount(kInteract), 0U);
        EXPECT_TRUE(step.RawEvents().empty());
        ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));
        ASSERT_TRUE(router.Dispatch(down, UiHit::kScene));
        ASSERT_TRUE(router.Dispatch(up, UiHit::kEditor));
        auto click = Desktop.System().BeginStep(Play.Context());
        ASSERT_TRUE(click);
        EXPECT_EQ(click->RawEvents().size(), 2U);
        ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));
        ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kEscape, .Logical = {}, .Down = true}),
                                    UiHit::kScene));
        ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kEscape, .Logical = {}}), UiHit::kScene));
        EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    }
    ASSERT_TRUE(router.Dispatch(down, UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(up, UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(press, UiHit::kScene));
    CheckStep(1, true);
    ASSERT_TRUE(router.Dispatch(
        window::WindowEvent{.Actual = {}, .Kind = window::EventKind::kFocusLost, .Timestamp = {}}, UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(
        window::WindowEvent{.Actual = {}, .Kind = window::EventKind::kFocusGained, .Timestamp = {}}, UiHit::kScene));
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    EXPECT_EQ(router.Route(down, UiHit::kScene), editor::InputRoute::kFocusOnly);
    EXPECT_EQ(router.Route(up, UiHit::kScene), editor::InputRoute::kFocusOnly);
}
TEST_F(EditorRouting, EditorStep)
{
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kLeftControl, .Logical = {}, .Down = true}),
                                UiHit::kEditor));
    ASSERT_TRUE(
        router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true}), UiHit::kEditor));
    ASSERT_TRUE(router.Dispatch(Sample(TextCommitEvent{"中文"}), UiHit::kEditor));
    const auto frame = [&]
    {
        platform.NewFrame({.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = 600, .Height = 400}},
                          0.016F);
    };
    frame();
    EXPECT_TRUE(PhysicalControlDown());
    EXPECT_TRUE(ImGui::IsKeyDown(ImGuiKey_E));
    auto count = ImGui::GetIO().InputQueueCharacters.Size;
    ImGui::Render();
    frame();
    count += ImGui::GetIO().InputQueueCharacters.Size;
    EXPECT_EQ(count, 2);
    ImGui::Render();
    const auto editorId = Desktop.EditorContext().value_or(ContextId{});
    ASSERT_NE(editorId, ContextId{});
    auto editorStep = Desktop.System().BeginStep(editorId);
    ASSERT_TRUE(editorStep);
    EXPECT_TRUE(editorStep->RawEvents().empty());
    ASSERT_TRUE(Desktop.System().EndStep(editorId));
}

TEST_F(EditorRouting, NativeCommitAfterFocusClickDoesNotReachPlay)
{
    editor::EditorPlatform platform;
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(router.StartPlay(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kEditor));
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{}), UiHit::kEditor));
    ASSERT_EQ(router.Focus(), InputFocus::kEditor);
    const auto session = std::make_shared<const app::detail::TextInputSession>();
    const app::detail::DesktopTextEvent pending{.Sample = Sample(TextCommitEvent{"旧提交"}), .Session = session};
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kScene));
    ASSERT_EQ(router.Focus(), InputFocus::kGame);
    ASSERT_TRUE(router.Dispatch(pending, UiHit::kScene));
    const auto step = Desktop.System().BeginStep(Play.Context());
    ASSERT_TRUE(step);
    EXPECT_TRUE(step->RawEvents().empty());
    EXPECT_TRUE(Desktop.System().EndStep(Play.Context()));
}
TEST_F(EditorRouting, CloseCancel)
{
    editor::EditorPlatform platform;
    editor::EditorRouter router(Desktop, platform, Play);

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
    ASSERT_TRUE(router.StartPlay(session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(session, true, {}));

    const auto id = Play.Context();
    {
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        Play.Play().RequestClose(documents);
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kScene));
        ASSERT_TRUE(Play.Play().ResolveClose(documents, editor::DirtyChoice::kCancel));
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{}), UiHit::kScene));
        EXPECT_EQ(router.Focus(), InputFocus::kEditor);
        EXPECT_EQ(id, Play.Context());
        auto after = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(after);
        EXPECT_EQ(&**world, &**after);
    }
    auto step = Desktop.System().BeginStep(id);
    ASSERT_TRUE(step);
    EXPECT_TRUE(step->RawEvents().empty());
    ASSERT_TRUE(Desktop.System().EndStep(id));
    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(session, Operation));
    EXPECT_TRUE(documents.Close());
}
TEST_F(EditorRouting, FailedFocusStillSubmitsOnce)
{
    ASSERT_TRUE(Play.BindDriver(FailureWindow));
    editor::EditorPlatform platform;
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(router.StartPlay(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));

    const auto position = Sample(MousePositionEvent{});
    ASSERT_TRUE(router.Dispatch(position, UiHit::kScene));
    const auto before = Desktop.System().BeginStep(Play.Context());
    ASSERT_TRUE(before);
    ASSERT_EQ(before->RawEvents().size(), 1U);
    const auto previous = before->RawEvents().front().Sequence;
    ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));

    FailureWindow.FailNext = true;
    EXPECT_FALSE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kEditor));
    EXPECT_EQ(router.Focus(), InputFocus::kGame);
    ASSERT_TRUE(router.Dispatch(position, UiHit::kScene));
    const auto after = Desktop.System().BeginStep(Play.Context());
    ASSERT_TRUE(after);
    ASSERT_EQ(after->RawEvents().size(), 1U);
    EXPECT_EQ(after->RawEvents().front().Sequence, previous + 2);
    ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));

    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kEscape, .Logical = {}, .Down = true}),
                                UiHit::kScene));
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    EXPECT_EQ(router.Route(Sample(MouseButtonEvent{}), UiHit::kEditor), editor::InputRoute::kFocusOnly);
}
TEST_F(EditorRouting, DisconnectPreservesOtherDeviceControls)
{
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kEditor));
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Button = MouseButton::kRight, .Down = true}), UiHit::kEditor));
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}, 2), UiHit::kEditor));
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kLeftControl, .Logical = {}, .Down = true}),
                                UiHit::kEditor));
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kLeftShift, .Logical = {}, .Down = true}, 2),
                                UiHit::kEditor));
    RenderInputFrame(platform);
    RenderInputFrame(platform);
    ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Right));
    ASSERT_TRUE(PhysicalControlDown());
    ASSERT_TRUE(ImGui::GetIO().KeyShift);

    ASSERT_TRUE(router.Dispatch(Sample(DeviceDisconnectedEvent{}), UiHit::kEditor));
    RenderInputFrame(platform);
    EXPECT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Right));
    EXPECT_FALSE(PhysicalControlDown());
    EXPECT_TRUE(ImGui::GetIO().KeyShift);

    ASSERT_TRUE(router.Dispatch(Sample(DeviceDisconnectedEvent{}, 2), UiHit::kEditor));
    RenderInputFrame(platform);
    EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    EXPECT_FALSE(ImGui::GetIO().KeyShift);
}
TEST_F(EditorRouting, PlayClearsEditorModifiers)
{
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(Session.OpenPreview(Host, Workspace, kRoot, Report));
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kLeftControl, .Logical = {}, .Down = true}),
                                UiHit::kEditor));
    RenderInputFrame(platform);
    ASSERT_TRUE(PhysicalControlDown());

    Write("door.input", "E", "game.unknown");
    EXPECT_FALSE(router.StartPlay(Session, Report, Now));
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    RenderInputFrame(platform);
    EXPECT_TRUE(PhysicalControlDown());
    Write("door.input", "E");
    ASSERT_TRUE(router.StartPlay(Session, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    EXPECT_EQ(router.Focus(), InputFocus::kGame);
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kLeftControl, .Logical = {}}), UiHit::kScene));
    ASSERT_TRUE(router.Dispatch(Sample(KeyEvent{.Physical = PhysicalKey::kEscape, .Logical = {}, .Down = true}),
                                UiHit::kScene));
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    RenderInputFrame(platform);
    EXPECT_FALSE(ImGui::IsKeyDown(PG_PLATFORM_MACOS ? ImGuiKey_LeftSuper : ImGuiKey_LeftCtrl));
    EXPECT_FALSE(PhysicalControlDown());
}
TEST_F(EditorRouting, AssetDragFocus)
{
    const auto root = Project.Directory / "Drop";
    ASSERT_NO_FATAL_FAILURE(asset_tools::test::WriteOriginFixture(root / "Assets"));
    ASSERT_NO_FATAL_FAILURE(asset_tools::test::WriteAssetFixture(root / "Project.toml",
                                                                 "[project]\nid='00000000000000000000000000000001'\n"));
    ASSERT_NO_FATAL_FAILURE(asset_tools::test::WriteAssetFixture(root / "AssetStage.json", R"({
        "version":1,
        "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
        "owners":[{"id":"game","domain":"Project"}],
        "initialMappings":[],"cook":{"roots":[]}
    })"));
    const auto project = asset_tools::ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Windows");
    ASSERT_TRUE(project);
    editor::EditorAssetIndex index;
    ASSERT_TRUE(index.RefreshAuthor(*project));
    editor::SceneDocumentSession documents(Host, index, root, scene::BuiltinSceneSchema(), module::ModuleId{});
    ASSERT_EQ(documents.OpenScene("/Game/scenes/origin.scene", editor::DirtyChoice::kAsk).State,
              editor::EditorOpenState::kOpened);
    const scene::ObjectKey panel{.Placements = {{.Low = 0x1020}}, .Node = {.Low = 0x2001}};
    documents.Select(panel);
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorRouter router(Desktop, platform, Play);
    editor::EditorPanels panels;
    const auto frame = [&]
    {
        platform.NewFrame({.Content = {.Width = 1120, .Height = 720}, .Framebuffer = {.Width = 1120, .Height = 720}},
                          0.016F);
        panels.Draw(index, &documents);
        ImGui::Render();
    };
    frame();
    frame();
    auto* browser = ImGui::FindWindowByName("Assets");
    auto* inspector = ImGui::FindWindowByName("Inspector");
    ASSERT_NE(browser, nullptr);
    ASSERT_NE(inspector, nullptr);
    const auto start = browser->DC.CursorStartPos;
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(start.x + 10.F, start.y + (ImGui::GetFrameHeight() * 0.5F));
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    io.AddInputCharactersUTF8("brick.material");
    frame();
    frame();
    const auto* table = ImGui::TableFindByID(browser->GetID("Author assets"));
    ASSERT_NE(table, nullptr);
    const auto sourceX = table->OuterRect.Min.x + 10.F;
    const auto sourceY = table->OuterRect.Max.y - (ImGui::GetTextLineHeight() * 0.5F);
    const auto target = inspector->DC.CursorStartPos;
    const auto drop = [&](bool material, bool refresh)
    {
        ASSERT_TRUE(
            router.Dispatch(Sample(MousePositionEvent{.Position = {.X = sourceX, .Y = sourceY}}), UiHit::kEditor));
        frame();
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kEditor));
        frame();
        const auto token = panels.Browser().DragToken();
        ASSERT_NE(token, 0U);
        const float offset = material ? ImGui::GetFrameHeightWithSpacing() : 0.F;
        const auto targetY =
            target.y + ImGui::GetTextLineHeightWithSpacing() + offset + (ImGui::GetFrameHeight() * 0.5F);
        ASSERT_TRUE(router.Dispatch(Sample(MousePositionEvent{.Position = {.X = target.x + 12.F, .Y = targetY}}),
                                    UiHit::kEditor));
        frame();
        const auto* payload = ImGui::GetDragDropPayload();
        ASSERT_NE(payload, nullptr);
        EXPECT_TRUE(payload->IsDataType(editor::kAssetPayload));
        EXPECT_EQ(payload->DataSize, sizeof(token));
        if (refresh)
        {
            ASSERT_TRUE(index.RefreshAuthor(*project));
        }
        frame();
        ASSERT_NE(ImGui::GetCurrentContext()->DragDropAcceptIdCurr, 0U);
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{}), UiHit::kEditor));
        frame();
        EXPECT_FALSE(panels.Browser().TakeDrag(token));
        EXPECT_EQ(documents.Selection(), panel);
        EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    };
    ASSERT_NO_FATAL_FAILURE(drop(false, false));
    EXPECT_FALSE(documents.Workspace()->CanUndo());
    EXPECT_EQ(ImGui::GetCurrentContext()->NavWindow, browser);
    ASSERT_NO_FATAL_FAILURE(drop(true, true));
    EXPECT_FALSE(documents.Workspace()->CanUndo());
    EXPECT_EQ(ImGui::GetCurrentContext()->NavWindow, browser);
    ASSERT_NO_FATAL_FAILURE(drop(true, false));
    EXPECT_TRUE(documents.Workspace()->CanUndo());
    EXPECT_EQ(ImGui::GetCurrentContext()->NavWindow, inspector);
    EXPECT_TRUE(documents.Close());
}

TEST_F(EditorRouting, DisconnectCancelsDrag)
{
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorRouter router(Desktop, platform, Play);
    const auto draw = [&]
    {
        platform.NewFrame({.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = 600, .Height = 400}},
                          0.016F);
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({320, 240});
        ImGui::Begin("Assets");
        ImGui::SetCursorScreenPos({20, 50});
        ImGui::Button("Source", {100, 40});
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            constexpr int kAsset = 7;
            ImGui::SetDragDropPayload("Asset", &kAsset, sizeof(kAsset));
            ImGui::EndDragDropSource();
        }
        ImGui::End();
        ImGui::Render();
    };
    draw();
    ASSERT_TRUE(router.Dispatch(Sample(MousePositionEvent{.Position = {.X = 45, .Y = 65}}), UiHit::kEditor));
    draw();
    ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kEditor));
    draw();
    ASSERT_TRUE(router.Dispatch(Sample(MousePositionEvent{.Position = {.X = 210, .Y = 65}}), UiHit::kEditor));
    draw();
    ASSERT_NE(ImGui::GetDragDropPayload(), nullptr);

    ASSERT_TRUE(router.Dispatch(Sample(DeviceDisconnectedEvent{}), UiHit::kEditor));
    EXPECT_EQ(ImGui::GetDragDropPayload(), nullptr);
    draw();
    EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
}
TEST_F(EditorRouting, DisconnectPreservesCompletedClick)
{
    for (const bool firstDownConsumed : {false, true})
    {
        SCOPED_TRACE(firstDownConsumed);
        window::Window native;
        editor::EditorPlatform platform;
        ASSERT_TRUE(platform.Open(native, {}));
        editor::EditorRouter router(Desktop, platform, Play);
        unsigned clicks{};
        const auto draw = [&]
        {
            platform.NewFrame({.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = 600, .Height = 400}},
                              0.016F);
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({320, 240});
            ImGui::Begin("Assets");
            ImGui::SetCursorScreenPos({20, 50});
            if (ImGui::Button("Open", {100, 40}))
            {
                ++clicks;
            }
            ImGui::End();
            ImGui::Render();
        };
        draw();
        ASSERT_TRUE(router.Dispatch(Sample(MousePositionEvent{.Position = {.X = 45, .Y = 65}}), UiHit::kEditor));
        draw();
        const DeviceId disconnectedDevice = firstDownConsumed ? 3 : 2;
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}), UiHit::kEditor));
        if (firstDownConsumed)
        {
            draw();
            ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
        }
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{}), UiHit::kEditor));
        ASSERT_TRUE(router.Dispatch(Sample(MouseButtonEvent{.Down = true}, disconnectedDevice), UiHit::kEditor));
        ASSERT_TRUE(router.Dispatch(Sample(DeviceDisconnectedEvent{}, disconnectedDevice), UiHit::kEditor));
        draw();
        draw();
        draw();
        EXPECT_EQ(clicks, 1U);
        EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    }
}
} // namespace
} // namespace pg::input::test::play_fixture
