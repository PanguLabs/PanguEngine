#include "EditorProjectFixture.h"
#include <PanguPlatform.h>
#if PG_PLATFORM_WINDOWS
#include "NativeView.h"
#include "WindowController.h"
#include "WindowState.h"
#include <libloaderapi.h>
#include <minwindef.h>
#include <windef.h>
#include <windows.h> // IWYU pragma: keep
#include <winuser.h>
#endif
#include "../ECS/EcsHostFixture.h"
#include "../Input/InputFixture.h"
#include "DesktopEvents.h"
#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include "EditorRouter.h"
#include "EditorScenePreview.h"
#include "FakeFrameBackend.h"
#include "NativeSurface.h"
#include "PlayInputFixture.h"
#include "ProjectArguments.h"
#include "RendererDeclaration.h"
#include "SceneEditorModule.h"
#include <ApplicationModule.h>
#include <EcsModule.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <Error.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <InputModule.h>
#include <LogConfig.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <OverlayDraw.h>
#include <RegistrationContext.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneEditor.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <Window.h>
#include <WindowModule.h>
#include <World.h>
#include <WorldInput.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <flecs.h> // IWYU pragma: keep
#include <fstream>
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

static_assert(IMGUI_VERSION_NUM == 19310);
#ifndef IMGUI_HAS_DOCK
#error Dear ImGui docking is required
#endif

namespace
{
using pg::project::DesktopEditorMode;
[[nodiscard]] auto ParseDesktopEditorArguments(std::initializer_list<std::filesystem::path> args)
{
    std::vector<pg::project::DesktopEditorArgument> arguments;
    arguments.reserve(args.size());
    for (const auto& arg : args)
    {
        arguments.emplace_back(arg.native());
    }
    return pg::project::ParseDesktopEditorArguments(arguments);
}

TEST(EditorHost, LaunchModes)
{
    const auto project = ParseDesktopEditorArguments({"--project", "Project.toml"});
    if (!project)
    {
        FAIL() << "Expected project activation";
    }
    EXPECT_EQ(project->Mode, DesktopEditorMode::kActivate);
    EXPECT_EQ(project->Manifest, std::filesystem::path{"Project.toml"});
    EXPECT_FALSE(project->Scene);

    const auto play = ParseDesktopEditorArguments({"--project", "Project.toml", "--play-scene", "Main.scene"});
    if (!play)
    {
        FAIL() << "Expected the existing scene play mode";
    }
    EXPECT_EQ(play->Mode, DesktopEditorMode::kPlay);
    EXPECT_EQ(play->Scene, std::filesystem::path{"Main.scene"});

    const auto edit = ParseDesktopEditorArguments({"--edit-scene", "Main.scene", "--project", "Project.toml"});
    if (!edit)
    {
        FAIL() << "Expected scene edit with a path";
    }
    EXPECT_EQ(edit->Mode, DesktopEditorMode::kEdit);
    EXPECT_EQ(edit->Scene, std::filesystem::path{"Main.scene"});

    const auto defaultEdit = ParseDesktopEditorArguments({"--edit-scene", "--project", "Project.toml"});
    if (!defaultEdit)
    {
        FAIL() << "Expected scene edit without a path";
    }
    EXPECT_EQ(defaultEdit->Mode, DesktopEditorMode::kEdit);
    EXPECT_FALSE(defaultEdit->Scene);

    EXPECT_FALSE(ParseDesktopEditorArguments({"--project", "Project.toml", "--edit-scene", "--play-scene", "a"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--project", "Project.toml", "--play-scene", "a", "--edit-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--project", "Project.toml", "--edit-scene", "--edit-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--project"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--project", ""}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--project", "Project.toml", "--play-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--edit-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({"--play-scene", "Main.scene"}));
}

TEST(EditorHost, ProjectPathCanBeginWithDashes)
{
    const auto project = ParseDesktopEditorArguments({"--project", "--sample/Project.toml"});
    if (!project)
    {
        FAIL() << "Expected a required project path beginning with two dashes";
    }
    EXPECT_EQ(project->Mode, DesktopEditorMode::kActivate);
    EXPECT_EQ(project->Manifest, std::filesystem::path{"--sample/Project.toml"});
}

TEST(EditorHost, PlayScenePathCanBeginWithDashes)
{
    const auto play = ParseDesktopEditorArguments({"--project", "Project.toml", "--play-scene", "--intro.scene"});
    if (!play)
    {
        FAIL() << "Expected a required play scene path beginning with two dashes";
    }
    EXPECT_EQ(play->Mode, DesktopEditorMode::kPlay);
    EXPECT_EQ(play->Scene, std::filesystem::path{"--intro.scene"});
}

class EditorImGuiContext
{
public:
    EditorImGuiContext()
        : Previous(ImGui::GetCurrentContext())
        , Context(ImGui::CreateContext())
    {
        ImGui::SetCurrentContext(Context);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1200, 800};
        // Dear ImGui 的测试后端标志沿用有符号位掩码。
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        pg::editor::ConfigureEditorDocking();
    }

    EditorImGuiContext(const EditorImGuiContext&) = delete;
    EditorImGuiContext& operator=(const EditorImGuiContext&) = delete;
    EditorImGuiContext(EditorImGuiContext&&) = delete;
    EditorImGuiContext& operator=(EditorImGuiContext&&) = delete;
    ~EditorImGuiContext()
    {
        ImGui::DestroyContext(Context);
        ImGui::SetCurrentContext(Previous);
    }

private:
    ImGuiContext* Previous;
    ImGuiContext* Context;
};

TEST(EditorHost, OneWindowDockLayout)
{
    const EditorImGuiContext context;
    pg::editor::EditorPanels panels;
    const pg::editor::EditorAssetIndex assets;
    ImGui::NewFrame();
    const auto id = panels.Draw(assets);
    ImGui::Render();
    // DockSpace 在下一帧用已提交的面板计算停靠节点的最终几何。
    ImGui::NewFrame();
    EXPECT_EQ(panels.Draw(assets), id);
    ImGui::Render();

    EXPECT_EQ(ImGui::GetPlatformIO().Viewports.Size, 1);
    EXPECT_EQ(static_cast<unsigned>(ImGui::GetIO().ConfigFlags) &
                  static_cast<unsigned>(ImGuiConfigFlags_ViewportsEnable),
              0U);
    const auto* center = ImGui::DockBuilderGetCentralNode(id);
    ASSERT_NE(center, nullptr);
    EXPECT_NE(static_cast<unsigned>(center->MergedFlags) &
                  static_cast<unsigned>(ImGuiDockNodeFlags_NoDockingOverCentralNode),
              0U);
    EXPECT_NE(
        static_cast<unsigned>(center->MergedFlags) & static_cast<unsigned>(ImGuiDockNodeFlags_PassthruCentralNode), 0U);
    const auto* hierarchy = ImGui::FindWindowByName("Hierarchy");
    const auto* inspector = ImGui::FindWindowByName("Inspector");
    auto* browser = ImGui::FindWindowByName("Assets");
    ASSERT_NE(hierarchy, nullptr);
    ASSERT_NE(inspector, nullptr);
    ASSERT_NE(browser, nullptr);
    ASSERT_NE(hierarchy->DockNode, nullptr);
    ASSERT_NE(inspector->DockNode, nullptr);
    ASSERT_NE(browser->DockNode, nullptr);
    const auto* toolbar = ImGui::FindWindowByName("##MainMenuBar");
    ASSERT_NE(toolbar, nullptr);
    EXPECT_GE(hierarchy->DockNode->Pos.y, toolbar->Pos.y + toolbar->Size.y);
    EXPECT_LT(hierarchy->DockNode->Pos.x, center->Pos.x);
    EXPECT_GT(inspector->DockNode->Pos.x, center->Pos.x);
    EXPECT_GT(browser->DockNode->Pos.y, center->Pos.y);

    const auto assetsNode = browser->DockId;
    const auto centralId = center->ID;
    ImGui::DockBuilderDockWindow("Hierarchy", assetsNode);
    ImGui::DockBuilderFinish(id);
    const std::string ini{ImGui::SaveIniSettingsToMemory()};

    const EditorImGuiContext reopened;
    ImGui::LoadIniSettingsFromMemory(ini.data(), ini.size());
    auto* legacyInspector = ImGui::FindWindowSettingsByID(ImHashStr("Inspector"));
    ASSERT_NE(legacyInspector, nullptr);
    legacyInspector->DockId = centralId;
    ImGui::NewFrame();
    EXPECT_EQ(panels.Draw(assets), id);
    ImGui::Render();
    const auto* reopenedHierarchy = ImGui::FindWindowByName("Hierarchy");
    const auto* reopenedAssets = ImGui::FindWindowByName("Assets");
    ASSERT_NE(reopenedHierarchy, nullptr);
    ASSERT_NE(reopenedAssets, nullptr);
    EXPECT_EQ(reopenedHierarchy->DockId, assetsNode);
    EXPECT_EQ(reopenedAssets->DockId, assetsNode);
    const auto* restoredInspector = ImGui::FindWindowByName("Inspector");
    ASSERT_NE(restoredInspector, nullptr);
    EXPECT_NE(restoredInspector->DockId, centralId);
}

TEST(EditorHost, FocusRoundTripCancelsPositionDraft)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::error_code error;
    const auto project = std::filesystem::absolute("FocusDraft-" + std::to_string(stamp), error);
    ASSERT_FALSE(error);
    ASSERT_TRUE(std::filesystem::create_directories(project / "Assets", error)) << error.message();
    constexpr std::string_view kScene = "/Game/focus.scene";
    std::ofstream authored(project / "Assets" / kScene.substr(6));
    authored << R"({
        "version":2, "kind":"scene", "asset":"00000000000000000000000000000001",
        "nodes":[{"id":"00000000000000000000000000000002", "name":"Node", "parent":null,
          "components":[{"id":"70672e7363656e650000000000000001",
            "fields":[{"id":"00000000000000000000000000000001",
              "value":{"type":"70672e7363656e650000000000000001",
                "json":"[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]", "reference":null}}]}]}],
        "placements":[], "overrides":[]
    })";
    authored.close();
    ASSERT_TRUE(authored);

    pg::engine::EngineHost host;
    pg::engine::HostOperationReport report;
    ASSERT_TRUE(pg::ecs::test::StartEcsHost(host, report));
    pg::editor::EditorAssetIndex assets;
    ASSERT_NO_FATAL_FAILURE(pg::editor::test::PrepareEditorProject(assets, project));
    pg::editor::SceneDocumentSession documents(host, assets, project, pg::scene::BuiltinSceneSchema(), {});
    ASSERT_EQ(documents.OpenScene(kScene, pg::editor::DirtyChoice::kAsk).State, pg::editor::EditorOpenState::kOpened);
    documents.Select(pg::scene::ObjectKey{.Placements = {}, .Node = {.Low = 2}});

    const EditorImGuiContext context;
    pg::editor::EditorPanels panels;
    const auto frame = [&]
    {
        ImGui::NewFrame();
        panels.Draw(assets, &documents);
        ImGui::Render();
    };
    frame();
    frame();
    const auto* inspector = ImGui::FindWindowByName("Inspector");
    ASSERT_NE(inspector, nullptr);
    const auto start = inspector->DC.CursorStartPos;
    auto& io = ImGui::GetIO();
    const auto xFieldY = start.y + (2 * ImGui::GetTextLineHeightWithSpacing()) + (ImGui::GetFrameHeight() * 0.5F);
    io.AddMousePosEvent(start.x + ImGui::GetStyle().FramePadding.x, xFieldY);
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    io.AddInputCharactersUTF8("7");
    frame();
    const auto* input = ImGui::GetInputTextState(ImGui::GetActiveID());
    ASSERT_NE(input, nullptr);
    ASSERT_STREQ(input->TextA.Data, "7");
    ASSERT_FALSE(documents.Workspace()->IsDirty(documents.Root()));

    // 同一批次的失焦和重获焦点都必须保留。
    io.AddFocusEvent(false);
    io.AddFocusEvent(true);
    frame();
    EXPECT_EQ(std::ranges::count_if(ImGui::GetCurrentContext()->InputEventsTrail, [](const ImGuiInputEvent& event)
                                    { return event.Type == ImGuiInputEventType_Focus; }),
              2);
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    EXPECT_FALSE(documents.Workspace()->IsDirty(documents.Root()));
    EXPECT_FALSE(documents.Workspace()->CanUndo());
    EXPECT_TRUE(documents.Close());
}
using pg::editor::InputFocus;
using pg::editor::InputRoute;
using pg::editor::UiHit;
using pg::input::MouseButton;
using pg::input::PhysicalKey;
pg::input::Event Sample(pg::input::EventPayload payload)
{
    return {.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = std::move(payload)};
}
pg::input::Event Button(MouseButton button, bool down)
{
    return Sample(pg::input::MouseButtonEvent{.Button = button, .Down = down});
}
pg::input::Event Key(PhysicalKey key, bool down, bool repeat = false, bool ime = false)
{
    return Sample(
        pg::input::KeyEvent{.Physical = key, .Logical = {}, .Down = down, .Repeat = repeat, .ConsumedByIme = ime});
}
pg::window::WindowEvent Notice(pg::window::EventKind kind)
{
    return {.NativeGeneration = 1, .Actual = {.Id = 1}, .Kind = kind, .Timestamp = {}};
}
struct EditorRoutingHost : pg::input::test::play_fixture::PlayInput
{
    pg::editor::EditorPlatform Platform;
    pg::editor::EditorRouter Router{Desktop, Platform, Play};

protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(PlayInput::SetUp());
        ASSERT_TRUE(Session.OpenPreview(Host, Workspace, pg::input::test::play_fixture::kRoot, Report));
        ASSERT_TRUE(Router.StartPlay(Session, Report, Now));
        ASSERT_TRUE(Play.ConfirmStartup(Session, true, {}));
    }
};
TEST_F(EditorRoutingHost, EscapeAndToolbar)
{
    const auto down = Button(MouseButton::kLeft, true);
    const auto up = Button(MouseButton::kLeft, false);
    for (const bool pressed : {true, false})
    {
        ASSERT_TRUE(Router.Dispatch(Key(PhysicalKey::kEscape, pressed, false, true), UiHit::kScene));
    }
    EXPECT_EQ(Router.Focus(), InputFocus::kGame);
    EXPECT_EQ(Router.Route(down, UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(Router.Route(Key(PhysicalKey::kEscape, true), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(Router.Focus(), InputFocus::kEditor);
    EXPECT_EQ(Router.Route(up, UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(Router.Route(Key(PhysicalKey::kEscape, false), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(Router.Route(down, UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(Router.Route(up, UiHit::kEditor), InputRoute::kFocusOnly);
    EXPECT_EQ(Router.Route(down, UiHit::kEditor), InputRoute::kEditor);
    EXPECT_EQ(Router.Route(up, UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(Router.Route(Key(PhysicalKey::kE, true), UiHit::kEditor), InputRoute::kEditor);
}
TEST_F(EditorRoutingHost, EditorDragKeepsSceneClickAndKeysInEditor)
{
    EXPECT_EQ(Router.Route(Button(MouseButton::kLeft, true), UiHit::kEditor), InputRoute::kEditor);
    EXPECT_EQ(Router.Route(Button(MouseButton::kRight, true), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(Router.Focus(), InputFocus::kEditor);
    for (const bool down : {true, false})
    {
        EXPECT_EQ(Router.Route(Key(PhysicalKey::kE, down), UiHit::kScene), InputRoute::kEditor);
    }
    for (const auto button : {MouseButton::kLeft, MouseButton::kRight})
    {
        EXPECT_EQ(Router.Route(Button(button, false), UiHit::kScene), InputRoute::kEditor);
    }
    EXPECT_EQ(Router.Route(Button(MouseButton::kLeft, true), UiHit::kScene), InputRoute::kFocusOnly);
}
TEST_F(EditorRoutingHost, CaptureLossPreservesGameKeyboardEvents)
{
    ASSERT_TRUE(Router.Dispatch(Button(MouseButton::kLeft, true), UiHit::kScene));
    ASSERT_TRUE(Router.Dispatch(Key(PhysicalKey::kE, true), UiHit::kScene));
    ASSERT_TRUE(Router.Dispatch(Notice(pg::window::EventKind::kCaptureLost), UiHit::kScene));
    EXPECT_EQ(Router.Focus(), InputFocus::kGame);
    EXPECT_EQ(Router.Route(Button(MouseButton::kLeft, false), UiHit::kEditor), InputRoute::kFocusOnly);
    CheckStep(1, true);
    ASSERT_TRUE(Router.Dispatch(Key(PhysicalKey::kE, false), UiHit::kScene));
    CheckStep(0, false);
}
TEST_F(EditorRoutingHost, OrderedSystemReleaseAndFocusLoss)
{
    for (const auto& event : {
             Key(PhysicalKey::kE, true),
             Key(PhysicalKey::kE, true, true),
             Key(PhysicalKey::kE, false),
             Key(PhysicalKey::kE, true),
             Button(MouseButton::kRight, true),
         })
    {
        ASSERT_TRUE(Router.Dispatch(event, UiHit::kScene));
    }
    ASSERT_TRUE(Router.Dispatch(Notice(pg::window::EventKind::kFocusLost), UiHit::kScene));
    EXPECT_EQ(Router.Focus(), InputFocus::kEditor);
    EXPECT_EQ(Router.Route(Button(MouseButton::kRight, false), UiHit::kEditor), InputRoute::kFocusOnly);
    const auto step = Desktop.System().BeginStep(Play.Context());
    ASSERT_TRUE(step);
    const auto changes = step->Changes(pg::input::test::kInteract);
    ASSERT_FALSE(changes.empty());
    EXPECT_EQ(changes.back().Reason, pg::input::CancelReason::kFocusLost);
    EXPECT_EQ(step->PressCount(pg::input::test::kInteract), 2U);
    ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));
}

#if PG_PLATFORM_WINDOWS
class NativeInputWindows
{
public:
    void Open()
    {
        const std::array queries{pg::window::QueryWindowModule, pg::input::QueryInputModule};
        pg::engine::HostStartupConfig config{};
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = pg::log::OutputMask::kNone;
        config.Logging.Required = pg::log::OutputMask::kNone;
        ASSERT_TRUE(Host.Start(config, Report));
        ASSERT_TRUE(Native.Open({.Title = "Input Test", .Content = {320, 240}}, pg::window::Role::kEditor, Events));
        SetForegroundWindow(Handle());
        SetFocus(Handle());
        ASSERT_EQ(GetFocus(), Handle());
        ASSERT_TRUE(Platform.Open(Native, {}));
        ASSERT_TRUE(Play.BindDriver(Driver));
        Other = CreateWindowExW(0, L"STATIC", L"Capture destination", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
        ASSERT_NE(Other, nullptr);
        Dispatch();
    }
    NativeInputWindows() = default;
    NativeInputWindows(const NativeInputWindows&) = delete;
    NativeInputWindows& operator=(const NativeInputWindows&) = delete;
    NativeInputWindows(NativeInputWindows&&) = delete;
    NativeInputWindows& operator=(NativeInputWindows&&) = delete;
    ~NativeInputWindows()
    {
        if (Other != nullptr)
        {
            DestroyWindow(Other);
        }
        EXPECT_TRUE(Native.Close());
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }
    [[nodiscard]] HWND Handle() const { return pg::window::detail::BorrowNative(Native).Handle; }
    unsigned CaptureChanges()
    {
        Dispatch();
        return CaptureChangeCount;
    }
    void MoveCapture()
    {
        EXPECT_EQ(SetCapture(Other), Handle());
        EXPECT_EQ(GetCapture(), Other);
        Dispatch();
    }
    void Send(UINT message, WPARAM keyOrButtons = 0, LPARAM data = 0)
    {
        if (message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONUP)
        {
            const auto scale = Native.Current().Scale;
            data = MAKELPARAM(static_cast<int>(LOWORD(data) * scale), static_cast<int>(HIWORD(data) * scale));
        }
        SendMessageW(Handle(), message, keyOrButtons, data);
        Dispatch();
        if (message == WM_LBUTTONDOWN && GetForegroundWindow() != Handle())
        {
            // 隔离测试桌面无前台窗口时，先验证拒绝，再用生产捕获原语驱动同步释放。
            ASSERT_NE(GetCapture(), Handle());
            ASSERT_TRUE(pg::window::detail::AcquireFocusedCapture(Handle()));
        }
    }
    void BeginFrame()
    {
        Dispatch();
        Platform.NewFrame(Native.Current(), 1.F / 60.F);
    }
    void Frame()
    {
        BeginFrame();
        ImGui::Render();
    }

private:
    void Dispatch()
    {
        for (;;)
        {
            const auto pending = Events.Drain();
            if (pending.empty())
            {
                break;
            }
            for (const auto& event : pending)
            {
                if (const auto* notice = std::get_if<pg::window::WindowEvent>(&event);
                    notice != nullptr && notice->Kind == pg::window::EventKind::kCaptureLost)
                {
                    ++CaptureChangeCount;
                }
                ASSERT_TRUE(Router.Dispatch(event, UiHit::kEditor));
            }
        }
    }
    pg::engine::EngineHost Host;
    pg::engine::HostOperationReport Report;
    pg::app::detail::DesktopEvents Events;
    pg::window::Window Native;
    pg::app::detail::NativeWindowDriver Driver{Native};
    pg::app::detail::DesktopInput Desktop;
    pg::editor::EditorProject Project{};
    pg::editor::PlayInput Play{Host, Desktop, Project};
    pg::editor::EditorPlatform Platform;
    pg::editor::EditorRouter Router{Desktop, Platform, Play};
    HWND Other{};
    unsigned CaptureChangeCount{};
};
TEST(EditorInput, NativeCaptureTransferClearsMouseWithoutClearingKeyboard)
{
    NativeInputWindows windows;
    ASSERT_NO_FATAL_FAILURE(windows.Open());
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32));
    ASSERT_EQ(GetCapture(), windows.Handle());
    windows.Frame();
    ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    windows.Send(WM_KEYDOWN, 'A', MAKELPARAM(1, 0x1E));
    windows.Frame();
    ASSERT_TRUE(ImGui::IsKeyDown(ImGuiKey_A));

    // 左键释放由另一个 HWND 接收。编辑器只能从捕获变更结束拖拽。
    windows.MoveCapture();
    ASSERT_EQ(windows.CaptureChanges(), 1U);
    windows.Frame();
    EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    EXPECT_TRUE(ImGui::IsKeyDown(ImGuiKey_A));
    EXPECT_NE(ReleaseCapture(), FALSE);

    // 捕获也可能被直接释放，且原按下还没被 ImGui 消费。
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32));
    ASSERT_EQ(GetCapture(), windows.Handle());
    EXPECT_NE(ReleaseCapture(), FALSE);
    ASSERT_EQ(windows.CaptureChanges(), 2U);
    windows.Frame();
    EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    EXPECT_TRUE(ImGui::IsKeyDown(ImGuiKey_A));

    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32));
    ASSERT_EQ(GetCapture(), windows.Handle());
    windows.Frame();
    ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    windows.Send(WM_CANCELMODE);
    EXPECT_EQ(GetCapture(), nullptr);
    windows.Frame();
    EXPECT_FALSE(ImGui::IsMouseDown(ImGuiMouseButton_Left));
    EXPECT_TRUE(ImGui::IsKeyDown(ImGuiKey_A));
}

TEST(EditorInput, NativeButtonReleaseSurvivesSynchronousCaptureChange)
{
    NativeInputWindows windows;
    ASSERT_NO_FATAL_FAILURE(windows.Open());
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32));
    ASSERT_EQ(GetCapture(), windows.Handle());
    windows.Frame();
    ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));

    windows.Send(WM_LBUTTONUP, 0, MAKELPARAM(32, 32));
    EXPECT_EQ(GetCapture(), nullptr);
    ASSERT_EQ(windows.CaptureChanges(), 0U);
    windows.Frame();
    EXPECT_TRUE(ImGui::IsMouseReleased(ImGuiMouseButton_Left));
}

enum class NativeDragEnd : std::uint8_t
{
    kCaptureTransfer,
    kCancelMode,
    kButtonRelease,
};

void CheckNativeDragDrop(NativeDragEnd end)
{
    NativeInputWindows windows;
    ASSERT_NO_FATAL_FAILURE(windows.Open());
    static constexpr auto kPayload = "EditorInputDrag";
    bool preview{};
    bool delivered{};
    const auto draw = [&]
    {
        windows.BeginFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({320, 240});
        if (ImGui::Begin("Drag and drop"))
        {
            ImGui::SetCursorScreenPos({20, 50});
            ImGui::Button("Source", {100, 40});
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
            {
                constexpr int kValue = 7;
                ImGui::SetDragDropPayload(kPayload, &kValue, sizeof(kValue));
                ImGui::EndDragDropSource();
            }

            ImGui::SetCursorScreenPos({180, 50});
            ImGui::Button("Target", {100, 40});
            if (ImGui::BeginDragDropTarget())
            {
                if (const auto* payload =
                        ImGui::AcceptDragDropPayload(kPayload, ImGuiDragDropFlags_AcceptBeforeDelivery))
                {
                    preview |= payload->IsPreview();
                    delivered |= payload->IsDelivery();
                }
                ImGui::EndDragDropTarget();
            }
        }
        ImGui::End();
        ImGui::Render();
    };

    draw();
    windows.Send(WM_MOUSEMOVE, 0, MAKELPARAM(45, 65));
    draw();
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(45, 65));
    ASSERT_EQ(GetCapture(), windows.Handle());
    draw();
    windows.Send(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(210, 65));
    draw();
    draw();
    ASSERT_NE(ImGui::GetDragDropPayload(), nullptr);
    ASSERT_TRUE(preview);
    ASSERT_FALSE(delivered);

    // 保留尚未处理的目标区坐标，确保失捕后的下一帧仍命中先前的载荷接收区。
    windows.Send(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(211, 65));
    switch (end)
    {
    case NativeDragEnd::kCaptureTransfer:
        windows.MoveCapture();
        ASSERT_EQ(windows.CaptureChanges(), 1U);
        break;
    case NativeDragEnd::kCancelMode:
        windows.Send(WM_CANCELMODE);
        ASSERT_EQ(GetCapture(), nullptr);
        break;
    case NativeDragEnd::kButtonRelease:
        windows.Send(WM_LBUTTONUP, 0, MAKELPARAM(211, 65));
        ASSERT_EQ(GetCapture(), nullptr);
        ASSERT_EQ(windows.CaptureChanges(), 0U);
        break;
    }
    draw();
    EXPECT_EQ(delivered, end == NativeDragEnd::kButtonRelease);
    EXPECT_EQ(ImGui::GetDragDropPayload(), nullptr);
}

TEST(EditorInput, NativeCaptureTransferCancelsActiveDrag) { CheckNativeDragDrop(NativeDragEnd::kCaptureTransfer); }

TEST(EditorInput, NativeCancelModeCancelsActiveDrag) { CheckNativeDragDrop(NativeDragEnd::kCancelMode); }

TEST(EditorInput, NativeButtonReleaseDeliversActiveDrag) { CheckNativeDragDrop(NativeDragEnd::kButtonRelease); }

TEST(EditorInput, NativeCaptureTransferEndsWindowMoveBeforeNextPress)
{
    NativeInputWindows windows;
    ASSERT_NO_FATAL_FAILURE(windows.Open());
    const auto draw = [&]
    {
        windows.BeginFrame();
        ImGui::SetNextWindowPos({20, 20}, ImGuiCond_Once);
        ImGui::SetNextWindowSize({140, 100}, ImGuiCond_Once);
        ImGui::Begin("Moving window");
        ImGui::End();
        ImGui::Render();
    };

    draw();
    windows.Send(WM_MOUSEMOVE, 0, MAKELPARAM(60, 30));
    draw();
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(60, 30));
    draw();
    const auto* window = ImGui::FindWindowByName("Moving window");
    ASSERT_NE(window, nullptr);
    ASSERT_EQ(ImGui::GetCurrentContext()->MovingWindow, window);

    windows.MoveCapture();
    ASSERT_NE(ReleaseCapture(), FALSE);
    // 同一消息批次中再次按下，旧的移动动作应已结束。
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(250, 170));
    draw();
    EXPECT_NE(ImGui::GetCurrentContext()->MovingWindow, window);
    EXPECT_FLOAT_EQ(window->Pos.x, 20.0F);
    EXPECT_FLOAT_EQ(window->Pos.y, 20.0F);
}

#endif

struct EditorPlay : testing::Test
{
protected:
    virtual pg::Status StartHost()
    {
        const std::array queries{pg::ecs::QueryEcsModule, pg::input::QueryInputModule};
        pg::engine::HostStartupConfig config{};
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = pg::log::OutputMask::kNone;
        config.Logging.Required = pg::log::OutputMask::kNone;
        return Host.Start(config, HostReport);
    }

    void SetUp() override
    {
        ASSERT_TRUE(StartHost());
        Settings.AssetAccess = &Access;
        ASSERT_TRUE(Input.BindDriver(Driver));
        Project = std::filesystem::absolute("PlayProject");
        const auto& project = Project;
        std::filesystem::create_directories(project / "Assets");
        std::ofstream authored(project / "Assets" / kScene.substr(6));
        authored << R"({
            "version":2, "kind":"scene", "asset":"00000000000000000000000000000001",
            "nodes":[{"id":"00000000000000000000000000000002", "name":"Door", "parent":null,
              "components":[{"id":"70672e7363656e650000000000000001",
                "fields":[{"id":"00000000000000000000000000000001",
                  "value":{"type":"70672e7363656e650000000000000001",
                    "json":"[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]", "reference":null}}]}]}],
            "placements":[], "overrides":[]
        })";
        authored.close();
        ASSERT_TRUE(authored);
        ASSERT_NO_FATAL_FAILURE(pg::editor::test::PrepareEditorProject(Assets, project));
        Documents = std::make_unique<pg::editor::SceneDocumentSession>(
            Host, Assets, project, pg::scene::BuiltinSceneSchema(), pg::module::ModuleId{});
        ASSERT_EQ(Documents->OpenScene(kScene, pg::editor::DirtyChoice::kAsk).State,
                  pg::editor::EditorOpenState::kOpened);
    }

    void TearDown() override
    {
        if (Documents)
        {
            if (Input.Context() != 0)
            {
                EXPECT_TRUE(Input.FinishStop(*Documents->Play(), HostReport));
            }
            EXPECT_TRUE(Documents->Close());
            Documents.reset();
        }
        EXPECT_TRUE(Host.BeginShutdown(HostReport));
        EXPECT_TRUE(Host.TryFinishShutdown(HostReport));
    }

public:
    static constexpr std::string_view kScene = "/Game/play.scene";
    const pg::scene::ResolvedTarget Door{.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 2}}};
    pg::engine::EngineHost Host;
    pg::engine::HostOperationReport HostReport;
    pg::editor::EditorAssetIndex Assets;
    std::unique_ptr<pg::editor::SceneDocumentSession> Documents;
    std::filesystem::path Project;
    pg::input::test::play_fixture::Driver Driver;
    pg::app::detail::DesktopInput Desktop;
    pg::asset_tools::test::Access Access;
    pg::editor::EditorProject Settings{};
    pg::editor::PlayInput Input{Host, Desktop, Settings};
    pg::editor::EditorPlatform Platform;
    pg::editor::EditorRouter Router{Desktop, Platform, Input};
};

TEST_F(EditorPlay, PositionRejectsConsecutiveSigns)
{
    Documents->Select(Door.Object);
    const EditorImGuiContext context;
    pg::editor::EditorPanels panels;
    const auto frame = [&]
    {
        ImGui::NewFrame();
        panels.Draw(Assets, Documents.get());
        ImGui::Render();
    };
    frame();
    frame();
    const auto* inspector = ImGui::FindWindowByName("Inspector");
    ASSERT_NE(inspector, nullptr);
    const auto origin = inspector->DC.CursorStartPos;
    const auto fieldY = origin.y + (2 * ImGui::GetTextLineHeightWithSpacing()) + (ImGui::GetFrameHeight() * 0.5F);
    auto& io = ImGui::GetIO();
    const auto submit = [&](const char* value)
    {
        io.AddMousePosEvent(origin.x + ImGui::GetStyle().FramePadding.x, fieldY);
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        io.AddInputCharactersUTF8(value);
        frame();
        const auto* input = ImGui::GetInputTextState(ImGui::GetActiveID());
        ASSERT_NE(input, nullptr);
        ASSERT_STREQ(input->TextA.Data, value);
        io.AddKeyEvent(ImGuiKey_Enter, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Enter, false);
        frame();
    };
    for (const auto* value : {"++1", "+-1", "-+1"})
    {
        SCOPED_TRACE(value);
        ASSERT_NO_FATAL_FAILURE(submit(value));
        EXPECT_FALSE(Documents->Workspace()->IsDirty(Documents->Root()));
    }
    ASSERT_NO_FATAL_FAILURE(submit("+1"));
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
    const auto position = pg::editor::SceneDocumentSession::LocalPosition(
        Documents->AuthoringScene()->Recipe.Instances.front().Nodes.front());
    if (!position)
    {
        FAIL() << "位置字段未写入场景变换";
    }
    EXPECT_DOUBLE_EQ(position->at(0), 1.0);
}

TEST_F(EditorPlay, DoubleClickRollbackRestoresInspector)
{
    using pg::editor::AssetEntry;
    using pg::editor::DirtyChoice;
    using pg::editor::EditorOpenState;
    constexpr std::string_view kCandidate = "/Game/candidate.scene";
    constexpr std::string_view kTexture = "/Game/p.png";
    const auto folder = Project / "Assets";
    const auto candidate = folder / kCandidate.substr(6);
    std::ofstream(candidate) << R"({"version":2,"kind":"scene","asset":"00000000000000000000000000000003",
                                    "nodes":[],"placements":[],"overrides":[]})";
    const auto texture = folder / kTexture.substr(6);
    const auto metadata = folder / "p.png.meta";
    std::ofstream(texture) << "texture";
    std::ofstream(metadata)
        << R"({"version":1,"asset":"00000000000000000000000000007000","importer":"BaseColorTexture","settings":{}})";
    ASSERT_TRUE(Assets.RefreshAuthor(*Assets.Author()));
    ASSERT_TRUE(Assets.Disk().GlobalIssues.empty()) << Assets.Disk().GlobalIssues.front().Reason;
    ASSERT_TRUE(Documents->SetLocalPosition(Door, {2.0, 0.0, 0.0}));

    const auto entries = Assets.Entries();
    const auto candidateEntry = std::ranges::find(entries, kCandidate, &AssetEntry::Key);
    const auto textureEntry = std::ranges::find(entries, kTexture, &AssetEntry::Key);
    ASSERT_NE(candidateEntry, entries.end());
    ASSERT_NE(textureEntry, entries.end());

    for (const auto choice : {DirtyChoice::kCancel, DirtyChoice::kSave, DirtyChoice::kDiscard})
    {
        SCOPED_TRACE(static_cast<unsigned>(choice));
        Documents->Select(Door.Object);
        const EditorImGuiContext context;
        pg::editor::EditorPanels panels;
        auto& io = ImGui::GetIO();
        const auto frame = [&]
        {
            io.DeltaTime = 0.02F;
            ImGui::NewFrame();
            panels.Draw(Assets, Documents.get());
            ImGui::Render();
        };
        frame();
        frame();
        auto* browser = ImGui::FindWindowByName("Assets");
        const auto* inspector = ImGui::FindWindowByName("Inspector");
        ASSERT_NE(browser, nullptr);
        ASSERT_NE(inspector, nullptr);
        const auto* table = ImGui::TableFindByID(browser->GetID("Author assets"));
        ASSERT_NE(table, nullptr);
        const auto rowAt = [&](std::ptrdiff_t index)
        {
            const auto height = table->RowPosY2 - table->RowPosY1;
            const auto fromEnd = static_cast<float>(entries.size() - static_cast<std::size_t>(index)) - 0.5F;
            return ImVec2{table->OuterRect.Min.x + 10.F, table->OuterRect.Max.y - (fromEnd * height)};
        };
        const auto click = [&](ImVec2 point)
        {
            io.AddMousePosEvent(point.x, point.y);
            frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            frame();
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            frame();
        };
        const auto inspectorContent = [&]
        {
            // 记录内容区顶点，排除窗口标题与停靠标签。
            std::vector<std::array<float, 2>> positions;
            for (const auto& vertex : inspector->DrawList->VtxBuffer)
            {
                if (inspector->InnerRect.Contains(vertex.pos) && vertex.pos.y >= inspector->DC.CursorStartPos.y)
                {
                    positions.push_back({vertex.pos.x, vertex.pos.y});
                }
            }
            return positions;
        };
        if (choice == DirtyChoice::kSave)
        {
            click(rowAt(textureEntry - entries.begin()));
            ASSERT_FALSE(panels.TakeOpenRequest());
        }
        const auto previous = inspectorContent();
        ASSERT_FALSE(previous.empty());
        const auto candidateRow = rowAt(candidateEntry - entries.begin());
        click(candidateRow);
        ASSERT_FALSE(panels.TakeOpenRequest());
        EXPECT_NE(inspectorContent(), previous);
        click(candidateRow);
        const auto open = panels.TakeOpenRequest();
        ASSERT_TRUE(open);
        EXPECT_EQ(open->Key, kCandidate);
        EXPECT_EQ(open->Choice, DirtyChoice::kAsk);
        EXPECT_EQ(Documents->OpenScene(open->Key, open->Choice).State, EditorOpenState::kNeedsDecision);

        const auto authored = folder / kScene.substr(6);
        auto backup = authored;
        backup += ".backup";
        if (choice == DirtyChoice::kSave)
        {
            std::filesystem::rename(authored, backup);
            std::filesystem::create_directory(authored);
        }
        if (choice == DirtyChoice::kDiscard)
        {
            std::ofstream(candidate) << '{';
        }
        const auto result = Documents->OpenScene(open->Key, choice);
        if (choice == DirtyChoice::kSave)
        {
            std::filesystem::remove(authored);
            std::filesystem::rename(backup, authored);
            EXPECT_TRUE(result.EditFailure);
        }
        else if (choice == DirtyChoice::kDiscard)
        {
            EXPECT_TRUE(result.EditFailure);
        }
        panels.ShowOpenResult(open->Key, result);
        frame();
        EXPECT_EQ(result.State, EditorOpenState::kRetained);
        EXPECT_EQ(inspectorContent(), previous);
        EXPECT_EQ(Documents->Selection(), Door.Object);
        EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
        EXPECT_TRUE(Documents->Workspace()->CanUndo());
        if (choice == DirtyChoice::kDiscard)
        {
            click(rowAt(textureEntry - entries.begin()));
            ASSERT_TRUE(std::filesystem::remove(texture));
            ASSERT_TRUE(std::filesystem::remove(metadata));
            ASSERT_TRUE(Assets.RefreshAuthor(*Assets.Author()));
            panels.ShowRefreshResult();
            frame();
            EXPECT_FALSE(Documents->Selection());
        }
    }
}

TEST_F(EditorPlay, SimulationSlotSurvivesTableMigration)
{
    auto& session = *Documents->Play();
    pg::scene::SceneReport report;
    ASSERT_TRUE(Router.StartPlay(session, report, {}));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto world = session.PlayWorld().TryBorrow();
    ASSERT_TRUE(world);
    const auto& native = (*world)->Native();
    const auto tag = native.entity();
    native.system("MoveSimulationSlot")
        .kind(flecs::OnUpdate)
        .immediate()
        .run(
            [tag](flecs::iter& it)
            {
                const auto slot = it.world().lookup("::PanguSimulationSlot");
                it.world().entity(slot.id()).add(tag.id());
            });
    using namespace std::chrono_literals;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_EQ(Input.Step(session, start + 10ms), true);
    EXPECT_TRUE(native.lookup("::PanguSimulationSlot").has(tag));
    ASSERT_EQ(Input.Step(session, start + 20ms), true);
}

TEST_F(EditorPlay, MouseTransitionsReachSimulationInOrder)
{
    using namespace std::chrono_literals;
    const pg::editor::EditorPlay::Clock::time_point start{};
    auto& session = *Documents->Play();
    pg::scene::SceneReport report;
    ASSERT_TRUE(Router.StartPlay(session, report, start));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto world = session.PlayWorld().TryBorrow();
    ASSERT_TRUE(world);
    std::vector<pg::input::MouseButtonEvent> observed;
    std::vector<bool> keys;
    (*world)
        ->Native()
        .system("ObserveMouseTransitions")
        .kind(flecs::OnUpdate)
        .run(
            [&](flecs::iter&)
            {
                const auto step = pg::app::ReadSimulationInput(**world);
                ASSERT_TRUE(step && step->Actions);
                for (const auto& event : step->Actions->RawEvents())
                {
                    if (const auto* button = std::get_if<pg::input::MouseButtonEvent>(&event.Payload))
                    {
                        observed.push_back(*button);
                    }
                    if (const auto* key = std::get_if<pg::input::KeyEvent>(&event.Payload))
                    {
                        keys.push_back(key->Down);
                    }
                }
            });
    ASSERT_TRUE(Desktop.Focus(Desktop.EditorContext()));
    const auto click = [&]
    {
        for (const bool down : {true, false})
        {
            ASSERT_TRUE(Router.Dispatch(Button(MouseButton::kLeft, down), UiHit::kScene));
        }
    };
    click();
    using enum MouseButton;
    constexpr std::array kButtons{kLeft, kRight, kMiddle, kBack, kForward, kRight, kLeft};
    for (std::size_t i = 0; i < kButtons.size(); ++i)
    {
        ASSERT_TRUE(Router.Dispatch(Button(kButtons.at(i), i < 5), UiHit::kScene));
    }
    ASSERT_EQ(Input.Step(session, start + 10ms), true);
    ASSERT_TRUE(Router.Dispatch(Notice(pg::window::EventKind::kFocusLost), UiHit::kEditor));
    for (const auto button : {kMiddle, kBack, kForward})
    {
        ASSERT_TRUE(Router.Dispatch(Button(button, false), UiHit::kEditor));
    }
    ASSERT_TRUE(Router.Dispatch(Notice(pg::window::EventKind::kFocusGained), UiHit::kEditor));
    click();
    for (const bool down : {true, false})
    {
        ASSERT_TRUE(Router.Dispatch(Key(PhysicalKey::kE, down), UiHit::kScene));
    }
    ASSERT_EQ(Input.Step(session, start + 20ms), true);
    EXPECT_TRUE(std::ranges::equal(observed, kButtons, {}, &pg::input::MouseButtonEvent::Button));
    EXPECT_TRUE(std::ranges::equal(observed, std::array{true, true, true, true, true, false, false}, {},
                                   &pg::input::MouseButtonEvent::Down));
    EXPECT_EQ(keys, (std::vector<bool>{true, false}));
}

const pg::module::ModuleDefinition* QueryFakeEditorRenderer() noexcept
{
    using namespace pg;
    using namespace pg::renderer;
    using namespace pg::renderer::detail;
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor = {.Id = kRendererModuleId,
                       .Version = {.Major = 1},
                       .Dependencies = {},
                       .DisplayName = "Fake Editor Renderer",
                       .BuildIdentity = {}},
        .RegisterModule =
            [](module::RegistrationContext& registration) noexcept
        {
            return registration.DeclareFactory(
                kRendererSessionDeclaration, service::Scope::kHost,
                module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                                     {
                                         // RendererSession 不可移动，直接在拥有它的分配中构造。
                                         // NOLINTNEXTLINE(modernize-make-unique)
                                         auto renderer = std::unique_ptr<RendererSession>{new RendererSession(
                                             RendererSessionTestAccess::Make(std::make_unique<FakeFrameBackend>()))};
                                         const auto owned = context.Own(std::move(renderer));
                                         return owned ? Status{} : std::unexpected(owned.error());
                                     }});
        },
    };
    return &kDefinition;
}

class EditorRecovery : public EditorPlay
{
protected:
    pg::Status StartHost() override
    {
        const std::array queries{
            pg::ecs::QueryEcsModule,
            QueryFakeEditorRenderer,
            pg::input::QueryInputModule,
            pg::app::QueryApplicationModule,
            pg::editor::QuerySceneEditorModule,
            pg::window::QueryWindowModule,
        };
        return Host.Start({.AdditionalResidentQueries = queries,
                           .ResidentBindings = {},
                           .Modules = {},
                           .ModuleBindings = {},
                           .Logging = {.Directory = {}, .Enabled = pg::log::OutputMask::kNone}},
                          HostReport);
    }
};

TEST_F(EditorRecovery, DeviceLossAndFailedOpenPreserveBothWorlds)
{
    using namespace std::chrono_literals;
    using namespace pg::renderer;
    using pg::editor::EditorScenePreview;
    ASSERT_TRUE(Documents->SetLocalPosition(Door, {2.0, 0.0, 0.0}));
    auto& scene = *Documents->Play();
    const pg::editor::EditorPlay::Clock::time_point start{};
    pg::scene::SceneReport report;
    ASSERT_TRUE(Router.StartPlay(scene, report, start));
    ASSERT_TRUE(Input.ConfirmStartup(scene, true, {}));
    const auto renderer = AcquireRenderer(Host);
    ASSERT_TRUE(renderer);
    const auto borrow = renderer->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& session = **borrow;
    auto& backend = detail::RendererSessionTestAccess::FakeBackend(session);
    const auto surface = NativeSurface{WaylandSurface{.Context = &session}};
    RendererOpenDesc desc;
#if PG_PLATFORM_LINUX
    desc.PresentationSurface = &surface;
#endif
    const auto checkOpen = [&](std::size_t count)
    {
        EXPECT_EQ(backend.Observations().DeviceOpens, count);
#if PG_PLATFORM_LINUX
        EXPECT_EQ(backend.Observations().LastOpenSurface, &surface);
#endif
    };
    const pg::editor::EditorRenderDevice device(std::move(desc));
    ASSERT_TRUE(device.Open(session));
    checkOpen(1);
    EditorScenePreview preview;
    EditorScenePreview game;
    const auto previewScope = scene.PreviewReport().World;
    const auto playScope = report.World;
    const auto previewNode = scene.FindPreview(Door);
    const auto playNode = scene.FindPlay(Door);
    ASSERT_TRUE(previewNode);
    ASSERT_TRUE(playNode);
    ASSERT_TRUE(preview.Bind(Host, session, previewScope));
    ASSERT_TRUE(game.Bind(Host, session, playScope));
    ASSERT_TRUE(preview.Sync(session, scene.PreviewWorld()));
    ASSERT_TRUE(game.Sync(session, scene.PlayWorld()));
    const auto generation = session.OverlayDeviceGeneration();
    const PixelSize size{.Width = 64, .Height = 64};
    ASSERT_TRUE(session.Attach(SurfaceId{1}, surface, size));
    EditorImGuiContext ui;
    pg::editor::EditorOverlay overlay;
    pg::editor::EditorOverlay::Configure();
    const auto draw = [&](std::uint64_t deviceGeneration)
    {
        ImGui::NewFrame();
        ImGui::GetForegroundDrawList()->AddText({4, 4}, ImGui::GetColorU32(ImGuiCol_Text), "Preview");
        ImGui::Render();
        return overlay.Prepare(*ImGui::GetDrawData(), size, deviceGeneration);
    };
    const auto before = draw(generation);
    ASSERT_TRUE(before);
    ASSERT_FALSE(before->AtlasUpdates.empty());
    ASSERT_EQ(session.PresentOverlay(game.Drawable(), {}, {}, *before), FrameResult::kPresentRequested);
    overlay.ConfirmPresented();

    backend.Controls().NextRetireError = MakeRendererError(RendererStage::kDrain, RendererError::kNativeFailure);
    const auto pending = device.Restart(session, preview, game);
    ASSERT_FALSE(pending);
    EXPECT_TRUE(IsSurfaceRetirementPending(pending.error()));
    EXPECT_TRUE(preview.Drawable());
    EXPECT_TRUE(game.Drawable());
    checkOpen(1);
    ASSERT_TRUE(device.Restart(session, preview, game));
    checkOpen(2);
    ASSERT_TRUE(preview.Bind(Host, session, previewScope));
    ASSERT_TRUE(game.Bind(Host, session, playScope));
    ASSERT_TRUE(preview.Sync(session, scene.PreviewWorld()));
    ASSERT_TRUE(game.Sync(session, scene.PlayWorld()));
    ASSERT_TRUE(session.Attach(SurfaceId{2}, surface, size));
    const auto replacementGeneration = session.OverlayDeviceGeneration();

    constexpr pg::NativeErrorCode kLoss{.Source = pg::NativeErrorSourceId{1}, .Value = 29};
    constexpr pg::NativeErrorCode kOpenFailure{.Source = pg::NativeErrorSourceId{1}, .Value = 51};
    const auto loss = MakeRendererError(RendererStage::kSubmit, RendererError::kDeviceLost, kLoss);
    backend.FailNext(RendererStage::kSubmit, RendererError::kDeviceLost, kLoss);
    const auto active = draw(replacementGeneration);
    ASSERT_TRUE(active);
    const auto failed = session.PresentOverlay(game.Drawable(), {}, {}, *active);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), loss);
    EXPECT_EQ(session.DeviceLostError(), loss);

    backend.FailNext(RendererStage::kOpen, RendererError::kNativeFailure, kOpenFailure);
    const auto unavailable = device.Restart(session, preview, game);
    ASSERT_FALSE(unavailable);
    EXPECT_EQ(unavailable.error(),
              MakeRendererError(RendererStage::kOpen, RendererError::kNativeFailure, kOpenFailure));
    EXPECT_FALSE(preview.Drawable());
    EXPECT_FALSE(game.Drawable());
    checkOpen(3);
    ASSERT_TRUE(device.Restart(session, preview, game));
    checkOpen(4);
    EXPECT_GT(session.OverlayDeviceGeneration(), replacementGeneration);
    ASSERT_TRUE(preview.Bind(Host, session, previewScope));
    ASSERT_TRUE(game.Bind(Host, session, playScope));
    ASSERT_TRUE(preview.Sync(session, scene.PreviewWorld()));
    ASSERT_TRUE(game.Sync(session, scene.PlayWorld()));
    EXPECT_TRUE(preview.Drawable());
    EXPECT_TRUE(game.Drawable());
    ASSERT_TRUE(session.Attach(SurfaceId{3}, surface, size));
    const auto after = draw(session.OverlayDeviceGeneration());
    ASSERT_TRUE(after);
    ASSERT_FALSE(after->AtlasUpdates.empty());
    EXPECT_EQ(after->AtlasUpdates.front().Kind, OverlayAtlasUpdateKind::kCreate);
    ASSERT_FALSE(after->Ranges.empty());
    EXPECT_EQ(after->Ranges.front().Texture.DeviceGeneration, session.OverlayDeviceGeneration());
    const auto recovered = session.PresentOverlay(game.Drawable(), {}, {}, *after);
    ASSERT_TRUE(recovered);
    EXPECT_EQ(*recovered, FrameResult::kPresentRequested);
    overlay.ConfirmPresented();
    EXPECT_EQ(scene.PreviewReport().World, previewScope);
    EXPECT_EQ(scene.FindPreview(Door), previewNode);
    EXPECT_EQ(scene.FindPlay(Door), playNode);
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
    EXPECT_TRUE(Documents->Workspace()->Undo());
    ASSERT_TRUE(game.Detach(session));
    ASSERT_TRUE(preview.Detach(session));
    EXPECT_TRUE(session.Close());
}

TEST_F(EditorPlay, CloseCancelPreservesWorld)
{
    using namespace std::chrono_literals;
    using pg::editor::DirtyChoice;
    ASSERT_TRUE(Documents->SetLocalPosition(Door, {2.0, 0.0, 0.0}));
    auto& session = *Documents->Play();
    auto& play = Input.Play();
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(Router.StartPlay(session, report, start));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto node = session.FindPlay(Door);
    ASSERT_TRUE(node);
    double progressed{};
    {
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        (*world)
            ->Native()
            .system("MoveTestDoor")
            .kind(flecs::OnUpdate)
            .run(
                [&](flecs::iter&)
                {
                    const auto step = pg::app::ReadSimulationInput(**world);
                    ASSERT_TRUE(step);
                    progressed += step->DeltaSeconds;
                    pg::scene::AffineTransform pose;
                    pose.Elements.at(12) = 2.0 + progressed;
                    ASSERT_TRUE(pg::app::QueueLocalTransform(**world, *node, pose));
                });
        const auto step = Input.Step(session, start + 500ms);
        ASSERT_TRUE(step && *step);
        ASSERT_NEAR(progressed, 0.5, 1.e-8);
        play.RequestClose(*Documents);
        ASSERT_TRUE(play.ConfirmingClose());
        EXPECT_EQ(Router.Route(Button(MouseButton::kLeft, true), UiHit::kScene), InputRoute::kEditor);
        EXPECT_EQ(Router.Route(Button(MouseButton::kLeft, false), UiHit::kScene), InputRoute::kEditor);
        const auto paused = Input.Step(session, start + 10500ms);
        ASSERT_TRUE(paused && !*paused);
        ASSERT_TRUE(play.ResolveClose(*Documents, DirtyChoice::kCancel));
        EXPECT_EQ(Router.Route(Button(MouseButton::kLeft, true), UiHit::kScene), InputRoute::kFocusOnly);
        const auto worldAfterCancel = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(worldAfterCancel);
        EXPECT_EQ(worldAfterCancel->Get(), world->Get());
        const auto first = Input.Step(session, start + 10500ms);
        ASSERT_TRUE(first && !*first);
        const auto pose = (*world)->Scenes().WorldTransform(*node);
        ASSERT_TRUE(pose);
        EXPECT_NEAR(pose->Elements.at(12), 2.5, 1.e-8);
        const auto resumed = Input.Step(session, start + 10750ms);
        ASSERT_TRUE(resumed && *resumed);
        EXPECT_NEAR(progressed, 0.75, 1.e-8);
    }
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
    EXPECT_TRUE(Documents->Workspace()->Undo());
}

TEST_F(EditorPlay, SkippedCloseFrameUsesNativeDecision)
{
    using pg::editor::DirtyChoice;
    using pg::renderer::FrameResult;
    using pg::window::DialogChoice;
    constexpr auto kPausedTime = std::chrono::seconds{10};
    constexpr auto kNextStep = std::chrono::milliseconds{100};
    ASSERT_TRUE(Documents->SetLocalPosition(Door, {2.0, 0.0, 0.0}));
    auto& session = *Documents->Play();
    auto& play = Input.Play();
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(Router.StartPlay(session, report, start));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto node = session.FindPlay(Door);
    ASSERT_TRUE(node);
    play.RequestClose(*Documents);
    EXPECT_FALSE(play.NeedsNativeClose());
    EXPECT_FALSE(play.ResolveOverlayClose(*Documents, FrameResult::kSkipped, DirtyChoice::kSave));
    ASSERT_TRUE(play.ConfirmingClose());
    EXPECT_TRUE(play.NeedsNativeClose());
    EXPECT_FALSE(play.Closing());
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
    play.RequestClose(*Documents);
    EXPECT_FALSE(play.ResolveOverlayClose(*Documents, FrameResult::kSkipped, DirtyChoice::kDiscard));
    EXPECT_FALSE(play.ResolveOverlayClose(*Documents, FrameResult::kPresentRequested, DirtyChoice::kCancel));
    EXPECT_EQ(Input.Step(session, start + kPausedTime), false);
    ASSERT_TRUE(play.ResolveNativeClose(*Documents, DialogChoice::kCancel));
    EXPECT_FALSE(play.ConfirmingClose());
    EXPECT_FALSE(play.NeedsNativeClose());
    EXPECT_FALSE(play.Closing());
    EXPECT_EQ(session.FindPlay(Door), node);
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
    EXPECT_EQ(Input.Step(session, start + kPausedTime), false);
    EXPECT_EQ(Input.Step(session, start + kPausedTime + kNextStep), true);

    play.RequestClose(*Documents);
    EXPECT_FALSE(play.NeedsNativeClose());
    const auto overlay = play.ResolveOverlayClose(*Documents, FrameResult::kPresentRequested, DirtyChoice::kCancel);
    ASSERT_TRUE(overlay && *overlay);
    EXPECT_FALSE(play.ConfirmingClose());
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));

    play.RequestClose(*Documents);
    EXPECT_FALSE(play.ResolveOverlayClose(*Documents, FrameResult::kSkipped, std::nullopt));
    ASSERT_TRUE(play.NeedsNativeClose());
    ASSERT_TRUE(play.ResolveNativeClose(*Documents, DialogChoice::kSave));
    EXPECT_TRUE(play.Closing());
    EXPECT_FALSE(Documents->Workspace()->IsDirty(Documents->Root()));
}

TEST_F(EditorPlay, BusyStopRetainsStateAndRestarts)
{
    using pg::editor::EditorPlay;
    auto& session = *Documents->Play();
    auto& play = Input.Play();
    pg::scene::SceneReport report;
    ASSERT_TRUE(Router.StartPlay(session, report, {}));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto first = session.FindPlay(Door);
    ASSERT_TRUE(first);
    {
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        play.RequestStop();
        EXPECT_FALSE(play.FinishStop(session, HostReport));
        EXPECT_EQ(play.Mode(), EditorPlay::State::kStopping);
    }
    ASSERT_TRUE(play.FinishStop(session, HostReport));
    EXPECT_EQ(play.Mode(), EditorPlay::State::kEditing);
    ASSERT_TRUE(Router.StartPlay(session, report, {}));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto second = session.FindPlay(Door);
    ASSERT_TRUE(second);
    EXPECT_NE(first->World, second->World);
    play.RequestClose(*Documents);
    EXPECT_TRUE(play.Closing());
    EXPECT_FALSE(play.ConfirmingClose());
}

TEST_F(EditorPlay, SaveFailureResumesAndSaveWritesAuthoringPose)
{
    using namespace std::chrono_literals;
    using pg::editor::DirtyChoice;
    ASSERT_TRUE(Documents->SetLocalPosition(Door, {2.0, 0.0, 0.0}));
    auto& session = *Documents->Play();
    auto& play = Input.Play();
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(Router.StartPlay(session, report, start));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    const auto node = session.FindPlay(Door);
    ASSERT_TRUE(node);
    {
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        pg::scene::AffineTransform simulated;
        simulated.Elements.at(12) = 8.0;
        ASSERT_TRUE((*world)->Scenes().SetLocalTransform(*node, simulated));

        play.RequestClose(*Documents);
        ASSERT_TRUE(play.ConfirmingClose());
        std::filesystem::rename("PlayProject/Assets", "PlayProject/Offline");
        const auto saveFailure = play.ResolveClose(*Documents, DirtyChoice::kSave);
        std::filesystem::rename("PlayProject/Offline", "PlayProject/Assets");
        ASSERT_FALSE(saveFailure);
        EXPECT_FALSE(play.Closing());
        EXPECT_FALSE(play.ConfirmingClose());
        EXPECT_EQ(session.FindPlay(Door), node);
        EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
        EXPECT_TRUE(Documents->Workspace()->CanUndo());
        const auto first = Input.Step(session, start + 10s);
        ASSERT_TRUE(first && !*first);
        const auto pose = (*world)->Scenes().WorldTransform(*node);
        ASSERT_TRUE(pose);
        EXPECT_NEAR(pose->Elements.at(12), 8.0, 1.e-8);
    }
    play.RequestClose(*Documents);
    ASSERT_TRUE(play.ResolveClose(*Documents, DirtyChoice::kSave));
    EXPECT_TRUE(play.Closing());
    EXPECT_FALSE(Documents->Workspace()->IsDirty(Documents->Root()));
    ASSERT_TRUE(Input.FinishStop(session, HostReport));
    ASSERT_TRUE(Documents->Close());
    ASSERT_TRUE(Assets.RefreshAuthor(*Assets.Author()));
    ASSERT_EQ(Documents->OpenScene(kScene, DirtyChoice::kAsk).State, pg::editor::EditorOpenState::kOpened);
    const auto& recipe = Documents->AuthoringScene()->Recipe;
    ASSERT_EQ(recipe.Instances.size(), 1U);
    ASSERT_EQ(recipe.Instances.front().Nodes.size(), 1U);
    const auto position = pg::editor::SceneDocumentSession::LocalPosition(recipe.Instances.front().Nodes.front());
    ASSERT_TRUE(position.has_value());
    EXPECT_DOUBLE_EQ(position->at(0), 2.0);
}

TEST_F(EditorPlay, WorldExitRequestsStop)
{
    using namespace std::chrono_literals;
    auto& session = *Documents->Play();
    auto& play = Input.Play();
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(Router.StartPlay(session, report, start));
    ASSERT_TRUE(Input.ConfirmStartup(session, true, {}));
    {
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        (*world)->Native().quit();
        const auto step = Input.Step(session, start + 10ms);
        ASSERT_TRUE(step && *step);
        EXPECT_EQ(play.Mode(), pg::editor::EditorPlay::State::kStopping);
    }
    EXPECT_TRUE(play.FinishStop(session, HostReport));
}

TEST_F(EditorPlay, InspectorStaysReadOnly)
{
    Documents->Select(Door.Object);
    const EditorImGuiContext context;
    pg::editor::EditorPanels panels;
    const auto frame = [&]
    {
        ImGui::NewFrame();
        panels.Draw(Assets, Documents.get(), {}, pg::editor::EditorPlay::State::kPlaying);
        ImGui::Render();
    };
    frame();
    frame();
    const auto* inspector = ImGui::FindWindowByName("Inspector");
    ASSERT_NE(inspector, nullptr);
    const auto start = inspector->DC.CursorStartPos;
    auto& io = ImGui::GetIO();
    const auto xFieldY = start.y + (2 * ImGui::GetTextLineHeightWithSpacing()) + (ImGui::GetFrameHeight() * 0.5F);
    io.AddMousePosEvent(start.x + ImGui::GetStyle().FramePadding.x, xFieldY);
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    const auto* input = ImGui::GetInputTextState(ImGui::GetActiveID());
    ASSERT_NE(input, nullptr);
    EXPECT_NE(static_cast<unsigned>(input->Flags) & static_cast<unsigned>(ImGuiInputTextFlags_ReadOnly), 0U);
    io.AddInputCharactersUTF8("7");
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    EXPECT_FALSE(Documents->Workspace()->IsDirty(Documents->Root()));
    EXPECT_FALSE(Documents->Workspace()->CanUndo());
}
} // namespace
