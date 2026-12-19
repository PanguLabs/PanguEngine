#include "../ECS/EcsHostFixture.h"
#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlay.h"
#include "EditorScenePreview.h"
#include "FakeFrameBackend.h"
#include "NativeSurface.h"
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
#include <InputModule.h>
#include <LogConfig.h>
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
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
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
#include <libloaderapi.h>
#include <memory>
#include <minwindef.h>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <winuser.h>

static_assert(IMGUI_VERSION_NUM == 19310);
#ifndef IMGUI_HAS_DOCK
#error Dear ImGui docking is required
#endif

namespace
{
using pg::project::DesktopEditorMode;
[[nodiscard]] auto ParseDesktopEditorArguments(std::initializer_list<std::wstring_view> args)
{
    return pg::project::ParseDesktopEditorArguments({args.begin(), args.size()});
}

TEST(EditorHost, LaunchModes)
{
    const auto project = ParseDesktopEditorArguments({L"--project", L"Project.toml"});
    if (!project)
    {
        FAIL() << "Expected project activation";
    }
    EXPECT_EQ(project->Mode, DesktopEditorMode::kActivate);
    EXPECT_EQ(project->Manifest, std::filesystem::path{L"Project.toml"});
    EXPECT_FALSE(project->Scene);

    const auto play = ParseDesktopEditorArguments({L"--project", L"Project.toml", L"--play-scene", L"Main.scene"});
    if (!play)
    {
        FAIL() << "Expected the existing scene play mode";
    }
    EXPECT_EQ(play->Mode, DesktopEditorMode::kPlay);
    EXPECT_EQ(play->Scene, std::filesystem::path{L"Main.scene"});

    const auto edit = ParseDesktopEditorArguments({L"--edit-scene", L"Main.scene", L"--project", L"Project.toml"});
    if (!edit)
    {
        FAIL() << "Expected scene edit with a path";
    }
    EXPECT_EQ(edit->Mode, DesktopEditorMode::kEdit);
    EXPECT_EQ(edit->Scene, std::filesystem::path{L"Main.scene"});

    const auto defaultEdit = ParseDesktopEditorArguments({L"--edit-scene", L"--project", L"Project.toml"});
    if (!defaultEdit)
    {
        FAIL() << "Expected scene edit without a path";
    }
    EXPECT_EQ(defaultEdit->Mode, DesktopEditorMode::kEdit);
    EXPECT_FALSE(defaultEdit->Scene);

    EXPECT_FALSE(ParseDesktopEditorArguments({L"--project", L"Project.toml", L"--edit-scene", L"--play-scene", L"a"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--project", L"Project.toml", L"--play-scene", L"a", L"--edit-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--project", L"Project.toml", L"--edit-scene", L"--edit-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--project"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--project", L""}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--project", L"Project.toml", L"--play-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--edit-scene"}));
    EXPECT_FALSE(ParseDesktopEditorArguments({L"--play-scene", L"Main.scene"}));
}

TEST(EditorHost, ProjectPathCanBeginWithDashes)
{
    const auto project = ParseDesktopEditorArguments({L"--project", L"--sample/Project.toml"});
    if (!project)
    {
        FAIL() << "Expected a required project path beginning with two dashes";
    }
    EXPECT_EQ(project->Mode, DesktopEditorMode::kActivate);
    EXPECT_EQ(project->Manifest, std::filesystem::path{L"--sample/Project.toml"});
}

TEST(EditorHost, PlayScenePathCanBeginWithDashes)
{
    const auto play =
        ParseDesktopEditorArguments({L"--project", L"Project.toml", L"--play-scene", L"--intro.scene.json"});
    if (!play)
    {
        FAIL() << "Expected a required play scene path beginning with two dashes";
    }
    EXPECT_EQ(play->Mode, DesktopEditorMode::kPlay);
    EXPECT_EQ(play->Scene, std::filesystem::path{L"--intro.scene.json"});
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
    const auto* browser = ImGui::FindWindowByName("Assets");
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
    constexpr std::string_view kScene = "focus.scene.json";
    std::ofstream authored(project / "Assets" / kScene);
    authored << R"({
        "version":1, "kind":"scene", "asset":"00000000000000000000000000000001",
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
    ASSERT_TRUE(assets.RefreshProject(project, {}));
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

    // Win32 后端在同一消息泵中收到 WM_KILLFOCUS 和 WM_SETFOCUS 时依次投递这两个事件。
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
using pg::editor::DecodeWindowInput;
using pg::editor::EditorInput;
using pg::editor::InputFocus;
using pg::editor::InputRoute;
using pg::editor::UiHit;

[[nodiscard]] pg::editor::WindowInputEvent InputMessage(UINT message, WPARAM key = 0, LPARAM state = 0)
{
    const auto event = DecodeWindowInput(message, key, state);
    EXPECT_TRUE(event);
    return event.value_or(pg::editor::WindowInputEvent{});
}

TEST(EditorInput, FocusClickConsumesRelease)
{
    EditorInput input;
    input.BeginPlay();
    input.GiveEditorFocus();
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Focus(), InputFocus::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP, 0, 0), UiHit::kEditor), InputRoute::kFocusOnly);
    EXPECT_TRUE(input.GameKeys().empty());
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP, 0, 0), UiHit::kEditor), InputRoute::kGame);
    ASSERT_EQ(input.GameKeys().size(), 2U);
    EXPECT_TRUE(input.GameKeys().front().Pressed);
    EXPECT_FALSE(input.GameKeys().back().Pressed);
}

TEST(EditorInput, EscapeAndToolbar)
{
    EditorInput input;
    input.BeginPlay();
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYDOWN, VK_ESCAPE, 0), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Focus(), InputFocus::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP, 0, 0), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYUP, VK_ESCAPE, 0), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP, 0, 0), UiHit::kScene), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kEditor), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP, 0, 0), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYDOWN, 'E', 0), UiHit::kEditor), InputRoute::kEditor);
    EXPECT_TRUE(std::ranges::equal(input.GameKeys() | std::views::transform(&pg::app::KeyTransition::Pressed),
                                   std::array{true, false}));
}

TEST(EditorInput, EditorDragKeepsSceneClickAndKeysInEditor)
{
    EditorInput input;
    input.BeginPlay();
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN), UiHit::kEditor), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_RBUTTONDOWN), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Focus(), InputFocus::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYDOWN, 'E'), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYUP, 'E'), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_RBUTTONUP), UiHit::kScene), InputRoute::kEditor);
    EXPECT_TRUE(input.GameKeys().empty());
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN), UiHit::kScene), InputRoute::kFocusOnly);
}

TEST(EditorInput, CaptureLossPreservesGameKeyTransitions)
{
    EditorInput input;
    input.BeginPlay();
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN), UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYDOWN, 'E'), UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_CAPTURECHANGED), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Focus(), InputFocus::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP), UiHit::kEditor), InputRoute::kFocusOnly);
    EXPECT_EQ(input.Route(InputMessage(WM_SYSKEYUP, 'E'), UiHit::kScene), InputRoute::kGame);
    EXPECT_TRUE(std::ranges::equal(input.GameKeys() | std::views::transform(&pg::app::KeyTransition::Pressed),
                                   std::array{true, true, false, false}));
}

class NativeInputWindows
{
public:
    NativeInputWindows() = default;
    NativeInputWindows(const NativeInputWindows&) = delete;
    NativeInputWindows& operator=(const NativeInputWindows&) = delete;
    NativeInputWindows(NativeInputWindows&&) = delete;
    NativeInputWindows& operator=(NativeInputWindows&&) = delete;

    ~NativeInputWindows()
    {
        if (Editor != nullptr)
        {
            RemovePropW(Editor, kInputWindow);
            DestroyWindow(Editor);
        }
        if (Other != nullptr)
        {
            DestroyWindow(Other);
        }
        if (Class != 0)
        {
            UnregisterClassW(kInputWindow, Instance);
        }
    }

    void Open(EditorInput& input)
    {
        ASSERT_NE(Instance, nullptr);
        WNDCLASSW description{};
        description.lpfnWndProc = OnMessage;
        description.hInstance = Instance;
        description.lpszClassName = kInputWindow;
        Class = RegisterClassW(&description);
        ASSERT_NE(Class, 0);
        Editor = CreateWindowExW(0, kInputWindow, L"Editor input", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr, Instance,
                                 nullptr);
        ASSERT_NE(Editor, nullptr);
        Other = CreateWindowExW(0, kInputWindow, L"Capture destination", WS_POPUP, 0, 0, 320, 240, nullptr, nullptr,
                                Instance, nullptr);
        ASSERT_NE(Other, nullptr);
        Input = &input;
        ASSERT_NE(SetPropW(Editor, kInputWindow, this), FALSE);
        ASSERT_TRUE(input.Open(Editor));
        ImGui::GetIO().IniFilename = nullptr;
    }

    [[nodiscard]] HWND Handle() const noexcept { return Editor; }
    [[nodiscard]] unsigned CaptureChanges() const noexcept { return CaptureChangeCount; }

    void MoveCapture() const
    {
        EXPECT_EQ(SetCapture(Other), Editor);
        EXPECT_EQ(GetCapture(), Other);
    }

    void Send(UINT message, WPARAM keyOrButtons = 0, LPARAM data = 0) const
    {
        SendMessageW(Editor, message, keyOrButtons, data);
    }

    void BeginFrame() const
    {
        Input->NewFrame({.LogicalWidth = 320, .LogicalHeight = 240, .DpiScale = 1, .Framebuffer = {320, 240}});
    }

    void Frame() const
    {
        BeginFrame();
        ImGui::Render();
    }

private:
    static LRESULT CALLBACK OnMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (auto* state = static_cast<NativeInputWindows*>(GetPropW(window, kInputWindow)))
        {
            if (message == WM_CAPTURECHANGED)
            {
                ++state->CaptureChangeCount;
            }
            if (const auto result = state->Input->HandleMessage(window, message, wParam, lParam); result != 0)
            {
                return result;
            }
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    static constexpr auto kInputWindow = L"PanguEditorInputTest";
    HINSTANCE Instance{GetModuleHandleW(nullptr)};
    ATOM Class{};
    HWND Editor{};
    HWND Other{};
    EditorInput* Input{};
    unsigned CaptureChangeCount{};
};

TEST(EditorInput, NativeCaptureTransferClearsMouseWithoutClearingKeyboard)
{
    NativeInputWindows windows;
    EditorInput input;
    ASSERT_NO_FATAL_FAILURE(windows.Open(input));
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

    input.BeginPlay();
    input.GiveEditorFocus();
    EXPECT_EQ(input.Route(InputMessage(WM_RBUTTONDOWN), UiHit::kScene), InputRoute::kFocusOnly);
}

TEST(EditorInput, NativeButtonReleaseSurvivesSynchronousCaptureChange)
{
    NativeInputWindows windows;
    EditorInput input;
    ASSERT_NO_FATAL_FAILURE(windows.Open(input));
    windows.Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(32, 32));
    ASSERT_EQ(GetCapture(), windows.Handle());
    windows.Frame();
    ASSERT_TRUE(ImGui::IsMouseDown(ImGuiMouseButton_Left));

    windows.Send(WM_LBUTTONUP, 0, MAKELPARAM(32, 32));
    EXPECT_EQ(GetCapture(), nullptr);
    ASSERT_EQ(windows.CaptureChanges(), 1U);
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
    EditorInput input;
    ASSERT_NO_FATAL_FAILURE(windows.Open(input));
    constexpr auto kPayload = "EditorInputDrag";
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
        ASSERT_EQ(windows.CaptureChanges(), 1U);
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
    EditorInput input;
    ASSERT_NO_FATAL_FAILURE(windows.Open(input));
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

TEST(EditorInput, OrderedSystemReleaseAndFocusLoss)
{
    EditorInput input;
    input.BeginPlay();
    const auto keyDown = InputMessage(WM_SYSKEYDOWN, 'E', 0);
    const auto repeat = InputMessage(WM_SYSKEYDOWN, 'E', static_cast<LPARAM>(std::uint32_t{1} << 30U));
    const auto keyUp = InputMessage(WM_SYSKEYUP, 'E', 0);
    EXPECT_EQ(input.Route(keyDown, UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(repeat, UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(keyUp, UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_KEYDOWN, 'E'), UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_RBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kGame);
    EXPECT_EQ(input.Route(InputMessage(WM_KILLFOCUS, 0, 0), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Focus(), InputFocus::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_RBUTTONUP, 0, 0), UiHit::kEditor), InputRoute::kFocusOnly);
    ASSERT_EQ(input.GameKeys().size(), 6U);
    EXPECT_TRUE(std::ranges::equal(input.GameKeys() | std::views::transform(&pg::app::KeyTransition::Pressed),
                                   std::array{true, false, true, true, false, false}));
}

TEST(EditorInput, ClosingKeepsInputInEditor)
{
    EditorInput input;
    input.BeginPlay();
    input.RequestClose();
    EXPECT_TRUE(input.TakeCloseRequest());
    EXPECT_FALSE(input.TakeCloseRequest());
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONUP, 0, 0), UiHit::kScene), InputRoute::kEditor);
    EXPECT_EQ(input.Focus(), InputFocus::kEditor);
    input.CancelClose();
    EXPECT_EQ(input.Route(InputMessage(WM_LBUTTONDOWN, 0, 0), UiHit::kScene), InputRoute::kFocusOnly);
}

class EditorPlay : public testing::Test
{
protected:
    virtual pg::Status StartHost() { return pg::ecs::test::StartEcsHost(Host, HostReport); }

    void SetUp() override
    {
        ASSERT_TRUE(StartHost());
        Project = std::filesystem::absolute("PlayProject");
        const auto& project = Project;
        std::filesystem::create_directories(project / "Assets");
        std::ofstream authored(project / "Assets" / kScene);
        authored << R"({
            "version":1, "kind":"scene", "asset":"00000000000000000000000000000001",
            "nodes":[{"id":"00000000000000000000000000000002", "name":"Door", "parent":null,
              "components":[{"id":"70672e7363656e650000000000000001",
                "fields":[{"id":"00000000000000000000000000000001",
                  "value":{"type":"70672e7363656e650000000000000001",
                    "json":"[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]", "reference":null}}]}]}],
            "placements":[], "overrides":[]
        })";
        authored.close();
        ASSERT_TRUE(authored);
        ASSERT_TRUE(Assets.RefreshProject(project, {}));
        Documents = std::make_unique<pg::editor::SceneDocumentSession>(
            Host, Assets, project, pg::scene::BuiltinSceneSchema(), pg::module::ModuleId{});
        ASSERT_EQ(Documents->OpenScene(kScene, pg::editor::DirtyChoice::kAsk).State,
                  pg::editor::EditorOpenState::kOpened);
    }

    void TearDown() override
    {
        if (Documents)
        {
            EXPECT_TRUE(Documents->Close());
            Documents.reset();
        }
        EXPECT_TRUE(Host.BeginShutdown(HostReport));
        EXPECT_TRUE(Host.TryFinishShutdown(HostReport));
    }

    static constexpr std::string_view kScene = "play.scene.json";
    const pg::scene::ResolvedTarget Door{.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 2}}};
    pg::engine::EngineHost Host;
    pg::engine::HostOperationReport HostReport;
    pg::editor::EditorAssetIndex Assets;
    std::unique_ptr<pg::editor::SceneDocumentSession> Documents;
    std::filesystem::path Project;
};

TEST_F(EditorPlay, DoubleClickRollbackRestoresInspector)
{
    using pg::editor::AssetEntry;
    using pg::editor::DirtyChoice;
    using pg::editor::EditorOpenState;
    constexpr std::string_view kCandidate = "candidate.scene.json";
    constexpr std::string_view kTexture = "p.png";
    const auto folder = Project / "Assets";
    const auto candidate = folder / kCandidate;
    std::ofstream(candidate) << R"({"version":1,"kind":"scene","asset":"00000000000000000000000000000003",
                                    "nodes":[],"placements":[],"overrides":[]})";
    std::ofstream(folder / kTexture) << "texture";
    ASSERT_TRUE(Assets.RefreshProject(Project, {}));
    ASSERT_TRUE(Assets.Issues().empty());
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
        const auto* browser = ImGui::FindWindowByName("Assets");
        const auto* inspector = ImGui::FindWindowByName("Inspector");
        ASSERT_NE(browser, nullptr);
        ASSERT_NE(inspector, nullptr);
        const auto rowAt = [&](std::ptrdiff_t index)
        {
            const auto start = browser->DC.CursorStartPos;
            return ImVec2{start.x + 10.0F,
                          start.y + ImGui::GetFrameHeightWithSpacing() +
                              (1.0F + static_cast<float>(index)) * ImGui::GetTextLineHeightWithSpacing() +
                              0.5F * ImGui::GetTextLineHeight()};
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

        const auto authored = folder / kScene;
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
            ASSERT_TRUE(std::filesystem::remove(folder / kTexture));
            panels.ShowRefreshResult(Assets.RefreshProject(Project, {}));
            frame();
            EXPECT_FALSE(Documents->Selection());
        }
    }
}

TEST_F(EditorPlay, SimulationSlotSurvivesTableMigration)
{
    const auto& session = *Documents->Play();
    const auto world = session.PreviewWorld().TryBorrow();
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
    ASSERT_TRUE(pg::app::AdvanceSimulation(**world, 0.01, {}));
    EXPECT_TRUE(native.lookup("::PanguSimulationSlot").has(tag));
    EXPECT_TRUE(pg::app::AdvanceSimulation(**world, 0.01, {}));
}

TEST_F(EditorPlay, MouseTransitionsReachSimulationInOrder)
{
    using namespace std::chrono_literals;
    using pg::app::Key;
    const pg::editor::EditorPlay::Clock::time_point start{};
    auto& session = *Documents->Play();
    pg::editor::EditorPlay play;
    pg::scene::SceneReport report;
    ASSERT_TRUE(play.Start(session, report, start));
    const auto world = session.PlayWorld().TryBorrow();
    ASSERT_TRUE(world);
    std::vector<pg::app::KeyTransition> observed;
    (*world)
        ->Native()
        .system("ObserveMouseTransitions")
        .kind(flecs::OnUpdate)
        .run(
            [&](flecs::iter&)
            {
                const auto step = pg::app::ReadSimulationInput(**world);
                ASSERT_TRUE(step);
                EXPECT_FALSE(step->Actions.has_value());
                observed.append_range(step->Keys);
            });

    EditorInput input;
    input.BeginPlay();
    input.GiveEditorFocus();
    const auto send = [&](UINT msg, WPARAM key = 0) { return input.Route(InputMessage(msg, key), UiHit::kScene); };
    EXPECT_EQ(send(WM_LBUTTONDOWN), InputRoute::kFocusOnly);
    EXPECT_EQ(send(WM_LBUTTONUP), InputRoute::kFocusOnly);
    EXPECT_TRUE(input.GameKeys().empty());
    EXPECT_EQ(send(WM_LBUTTONDOWN), InputRoute::kGame);
    EXPECT_EQ(send(WM_RBUTTONDOWN), InputRoute::kGame);
    EXPECT_EQ(send(WM_MBUTTONDOWN), InputRoute::kGame);
    EXPECT_EQ(send(WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON1)), InputRoute::kGame);
    EXPECT_EQ(send(WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON2)), InputRoute::kGame);
    EXPECT_EQ(send(WM_RBUTTONUP), InputRoute::kGame);
    EXPECT_EQ(send(WM_LBUTTONUP), InputRoute::kGame);
    const auto first = play.Step(session, start + 10ms, input.GameKeys());
    ASSERT_TRUE(first && *first);
    input.ConsumeGameKeys();
    EXPECT_EQ(send(WM_KILLFOCUS), InputRoute::kEditor);
    EXPECT_EQ(send(WM_MBUTTONUP), InputRoute::kFocusOnly);
    EXPECT_EQ(send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1)), InputRoute::kFocusOnly);
    EXPECT_EQ(send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2)), InputRoute::kFocusOnly);
    EXPECT_EQ(send(WM_LBUTTONDOWN), InputRoute::kFocusOnly);
    EXPECT_EQ(send(WM_LBUTTONUP), InputRoute::kFocusOnly);
    EXPECT_EQ(send(WM_KEYDOWN, 'E'), InputRoute::kGame);
    EXPECT_EQ(send(WM_KEYUP, 'E'), InputRoute::kGame);
    const auto resumed = play.Step(session, start + 20ms, input.GameKeys());
    ASSERT_TRUE(resumed && *resumed);

    EXPECT_TRUE(std::ranges::equal(observed | std::views::transform(&pg::app::KeyTransition::Key),
                                   std::array{Key::kMouseLeft, Key::kMouseRight, Key::kMouseMiddle, Key::kMouseX1,
                                              Key::kMouseX2, Key::kMouseRight, Key::kMouseLeft, Key::kMouseMiddle,
                                              Key::kMouseX1, Key::kMouseX2, Key::kE, Key::kE}));
    EXPECT_TRUE(
        std::ranges::equal(observed | std::views::transform(&pg::app::KeyTransition::Pressed),
                           std::array{true, true, true, true, true, false, false, false, false, false, true, false}));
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
    pg::editor::EditorPlay play;
    const pg::editor::EditorPlay::Clock::time_point start{};
    pg::scene::SceneReport report;
    ASSERT_TRUE(play.Start(scene, report, start));
    const auto renderer = AcquireRenderer(Host);
    ASSERT_TRUE(renderer);
    const auto borrow = renderer->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& session = **borrow;
    ASSERT_TRUE(session.Open());
    auto& backend = detail::RendererSessionTestAccess::FakeBackend(session);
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
    const auto surface = NativeSurface{WaylandSurface{}};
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

    constexpr pg::NativeErrorCode kLoss{.Source = pg::NativeErrorSourceId{1}, .Value = 29};
    constexpr pg::NativeErrorCode kOpenFailure{.Source = pg::NativeErrorSourceId{1}, .Value = 51};
    const auto loss = MakeRendererError(RendererStage::kSubmit, RendererError::kDeviceLost, kLoss);
    backend.FailNext(RendererStage::kSubmit, RendererError::kDeviceLost, kLoss);
    const auto active = draw(generation);
    ASSERT_TRUE(active);
    const auto failed = session.PresentOverlay(game.Drawable(), {}, {}, *active);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), loss);
    EXPECT_EQ(session.DeviceLostError(), loss);

    backend.FailNext(RendererStage::kOpen, RendererError::kNativeFailure, kOpenFailure);
    const auto unavailable = EditorScenePreview::RestartRenderer(session, {}, preview, game);
    ASSERT_FALSE(unavailable);
    EXPECT_EQ(unavailable.error(),
              MakeRendererError(RendererStage::kOpen, RendererError::kNativeFailure, kOpenFailure));
    EXPECT_FALSE(preview.Drawable());
    EXPECT_FALSE(game.Drawable());
    ASSERT_TRUE(EditorScenePreview::RestartRenderer(session, {}, preview, game));
    EXPECT_GT(session.OverlayDeviceGeneration(), generation);
    ASSERT_TRUE(preview.Bind(Host, session, previewScope));
    ASSERT_TRUE(game.Bind(Host, session, playScope));
    ASSERT_TRUE(preview.Sync(session, scene.PreviewWorld()));
    ASSERT_TRUE(game.Sync(session, scene.PlayWorld()));
    EXPECT_TRUE(preview.Drawable());
    EXPECT_TRUE(game.Drawable());
    ASSERT_TRUE(session.Attach(SurfaceId{2}, surface, size));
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
    pg::editor::EditorPlay play;
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(play.Start(session, report, start));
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
        const auto step = play.Step(session, start + 500ms, {});
        ASSERT_TRUE(step && *step);
        ASSERT_NEAR(progressed, 0.5, 1.e-8);
        play.RequestClose(*Documents);
        ASSERT_TRUE(play.ConfirmingClose());
        const auto paused = play.Step(session, start + 10500ms, {});
        ASSERT_TRUE(paused && !*paused);
        ASSERT_TRUE(play.ResolveClose(*Documents, DirtyChoice::kCancel));
        const auto worldAfterCancel = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(worldAfterCancel);
        EXPECT_EQ(worldAfterCancel->Get(), world->Get());
        const auto first = play.Step(session, start + 10500ms, {});
        ASSERT_TRUE(first && !*first);
        const auto pose = (*world)->Scenes().WorldTransform(*node);
        ASSERT_TRUE(pose);
        EXPECT_NEAR(pose->Elements.at(12), 2.5, 1.e-8);
        const auto resumed = play.Step(session, start + 10750ms, {});
        ASSERT_TRUE(resumed && *resumed);
        EXPECT_NEAR(progressed, 0.75, 1.e-8);
    }
    EXPECT_TRUE(Documents->Workspace()->IsDirty(Documents->Root()));
    EXPECT_TRUE(Documents->Workspace()->Undo());
}

TEST_F(EditorPlay, BusyStopRetainsStateAndRestarts)
{
    using pg::editor::EditorPlay;
    auto& session = *Documents->Play();
    EditorPlay play;
    pg::scene::SceneReport report;
    ASSERT_TRUE(play.Start(session, report, {}));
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
    ASSERT_TRUE(play.Start(session, report, {}));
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
    pg::editor::EditorPlay play;
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(play.Start(session, report, start));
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
        const auto first = play.Step(session, start + 10s, {});
        ASSERT_TRUE(first && !*first);
        const auto pose = (*world)->Scenes().WorldTransform(*node);
        ASSERT_TRUE(pose);
        EXPECT_NEAR(pose->Elements.at(12), 8.0, 1.e-8);
    }
    play.RequestClose(*Documents);
    ASSERT_TRUE(play.ResolveClose(*Documents, DirtyChoice::kSave));
    EXPECT_TRUE(play.Closing());
    EXPECT_FALSE(Documents->Workspace()->IsDirty(Documents->Root()));
    ASSERT_TRUE(Documents->Close());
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
    pg::editor::EditorPlay play;
    pg::scene::SceneReport report;
    const pg::editor::EditorPlay::Clock::time_point start{};
    ASSERT_TRUE(play.Start(session, report, start));
    {
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        (*world)->Native().quit();
        const auto step = play.Step(session, start + 10ms, {});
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
