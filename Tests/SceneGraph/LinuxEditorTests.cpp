#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include "EditorRouter.h"
#include "EditorScenePreview.h"
#include "PlayInputFixture.h"
#include <EditorAssetIndex.h>
#include <InputEvent.h>
#include <RendererTypes.h>
#include <SceneBuiltinSchema.h>
#include <SceneDocumentSession.h>
#include <SceneWorkspace.h>
#include <Window.h>
#include <WindowRequests.h>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <iterator>
#include <optional>
#include <stdlib.h>
#include <string>
#include <utility>

namespace pg::input::test::play_fixture
{
namespace
{
namespace fs = std::filesystem;

class ScopedEnvironment final
{
public:
    // CTest 在独立进程串行运行此用例，字体加载完成后再修改环境。
    // NOLINTBEGIN(concurrency-mt-unsafe)
    explicit ScopedEnvironment(const char* name)
        : Name(name)
    {
        if (const auto* value = getenv(name))
        {
            Previous = value;
        }
    }
    ScopedEnvironment(const ScopedEnvironment&) = delete;
    ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;
    ScopedEnvironment(ScopedEnvironment&&) = delete;
    ScopedEnvironment& operator=(ScopedEnvironment&&) = delete;
    ~ScopedEnvironment()
    {
        if (Previous)
        {
            EXPECT_EQ(setenv(Name, Previous->c_str(), 1), 0);
        }
        else
        {
            EXPECT_EQ(unsetenv(Name), 0);
        }
    }
    void Set(const fs::path& value) const { ASSERT_EQ(setenv(Name, value.c_str(), 1), 0); }
    void Unset() const { ASSERT_EQ(unsetenv(Name), 0); }
    // NOLINTEND(concurrency-mt-unsafe)

private:
    const char* Name;
    std::optional<std::string> Previous;
};

using LinuxEditor = PlayInput;

void MarkUnsaved(editor::SceneWorkspace& workspace)
{
    ASSERT_TRUE(workspace.Apply(
        {.Document = kRoot,
         .Operations = {{.Document = kRoot,
                         .Change = editor::RestoreNode{
                             .Node = {.Id = {.Low = 3}, .Name = "Unsaved", .Parent = {}, .Components = {}}}}}}));
}

TEST_F(LinuxEditor, LayoutAndText)
{
    const ScopedEnvironment config("XDG_CONFIG_HOME");
    const ScopedEnvironment home("HOME");
    const ScopedEnvironment overridePath("PANGU_EDITOR_LAYOUT_PATH");
    const ScopedEnvironment fontConfig("FONTCONFIG_FILE");
    const auto& root = Project.Directory;
    overridePath.Unset();
    home.Set(root / "home");
    config.Set(root / "config");
    EXPECT_EQ(editor::EditorLayoutPath(), (root / "config/PanguEngine/SceneEditor.ini").string());
    config.Set("relative");
    EXPECT_EQ(editor::EditorLayoutPath(), (root / "home/.config/PanguEngine/SceneEditor.ini").string());
    config.Unset();
    EXPECT_EQ(editor::EditorLayoutPath(), (root / "home/.config/PanguEngine/SceneEditor.ini").string());
    config.Set("/proc");
    EXPECT_TRUE(editor::EditorLayoutPath().empty());
    config.Set(root / "config");

    const auto emptyConfig = root / "fonts-empty.conf";
    std::ofstream(emptyConfig) << R"(<fontconfig/>)";
    fontConfig.Set(emptyConfig);
    {
        window::Window native;
        editor::EditorPlatform platform;
        ASSERT_TRUE(platform.Open(native, {}));
        EXPECT_EQ(ImGui::GetIO().Fonts->Sources.Size, 1);
        EXPECT_TRUE(platform.Diagnostic().contains("未找到中文字体"));
    }
    const fs::path noto = "/usr/share/fonts/opentype/noto";
    const bool hasNoto = fs::is_regular_file(noto / "NotoSansCJK-Regular.ttc");
    if (hasNoto)
    {
        const auto notoConfig = root / "fonts-noto.conf";
        std::ofstream(notoConfig) << "<fontconfig><dir>" << noto.string()
                                  << R"(</dir><cachedir prefix="relative">font-cache</cachedir>
                                  <match target="pattern"><edit name="family" mode="prepend">
                                  <string>Noto Sans CJK SC</string></edit></match></fontconfig>)";
        fontConfig.Set(notoConfig);
    }
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native));
    if (hasNoto)
    {
        const auto& sources = ImGui::GetIO().Fonts->Sources;
        EXPECT_EQ(sources.Size, 2);
        EXPECT_EQ(sources.back().FontNo, 2U);
        RecordProperty("NotoCjkFace", static_cast<int>(sources.back().FontNo));
    }

    editor::EditorAssetIndex assets;
    ASSERT_TRUE(assets.RefreshAuthor(*Index.Author()));
    editor::SceneDocumentSession documents(Host, assets, Project.Directory, BuiltinSceneSchema(), {});
    ASSERT_EQ(documents.OpenScene("/Game/test.scene", editor::DirtyChoice::kAsk).State,
              editor::EditorOpenState::kOpened);
    MarkUnsaved(*documents.Workspace());
    const auto readScene = [&]
    {
        std::ifstream file(root / "Assets/test.scene");
        return std::string(std::istreambuf_iterator<char>{file}, {});
    };
    const auto onDisk = readScene();
    ASSERT_FALSE(onDisk.empty());
    auto& scene = *documents.Play();
    editor::EditorRouter router(Desktop, platform, Play);
    const auto dispatch = [&](EventPayload payload, editor::UiHit hit = editor::UiHit::kEditor)
    {
        ASSERT_TRUE(
            router.Dispatch(Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = std::move(payload)}, hit));
    };
    editor::EditorPanels panels;
    std::array<char, 32> buffer{};
    ImRect item{};
    ImGuiPlatformImeData caret{};
    const auto draw = [&](unsigned width)
    {
        platform.NewFrame(
            {.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = width, .Height = width * 2 / 3}},
            0.016F);
        static_cast<void>(panels.Draw(assets, &documents, {}, Play.Play().Mode()));
        ImGui::SetNextWindowPos({80, 35});
        ImGui::SetNextWindowSize({300, 160});
        ImGui::Begin("Scene");
        if (ImGui::GetFrameCount() == 1)
        {
            ImGui::SetKeyboardFocusHere();
        }
        editor::EditorPlatform::InputText("Name", "", buffer);
        item = {ImGui::GetItemRectMin(), ImGui::GetItemRectMax()};
        caret = ImGui::GetCurrentContext()->PlatformImeData;
        EXPECT_FALSE(ImGui::IsKeyPressed(ImGuiKey_S));
        if (hasNoto)
        {
            EXPECT_NE(ImGui::GetFont()->GetFontBaked(ImGui::GetFontSize())->FindGlyphNoFallback(U'中'), nullptr);
        }
        ImGui::End();
        ImGui::Render();
    };
    draw(600);
    draw(600);
    EXPECT_EQ(ImGui::GetIO().IniFilename, (root / "config/PanguEngine/SceneEditor.ini.v2.ini").string());
    ASSERT_TRUE(caret.WantVisible);
    const auto normalItem = item;
    const auto normalCaret = caret;
    constexpr ImVec4 kScene{40, 50, 240, 170};
    constexpr renderer::PixelSize kNormalSize{.Width = 600, .Height = 400};
    constexpr renderer::PixelSize kFractionalSize{.Width = 900, .Height = 600};
    const auto normal = editor::EditorScenePreview::Viewport(kScene, *ImGui::GetDrawData(), kNormalSize);
    if (!normal)
    {
        FAIL() << "缺少 1× 场景视口";
    }
    EXPECT_EQ(normal->Pixels.Width, 200U);
    EXPECT_EQ(normal->Pixels.Height, 120U);
    dispatch(TextCompositionEvent{"中文"});
    dispatch(KeyEvent{.Physical = PhysicalKey::kS, .Logical = {}, .Down = true, .ConsumedByIme = true});
    draw(900);
    const auto* fractional = ImGui::GetDrawData();
    EXPECT_EQ(item.Min.x, normalItem.Min.x);
    EXPECT_EQ(item.Min.y, normalItem.Min.y);
    EXPECT_EQ(item.GetWidth(), normalItem.GetWidth());
    EXPECT_EQ(item.GetHeight(), normalItem.GetHeight());
    EXPECT_NEAR(caret.InputPos.x, normalCaret.InputPos.x, 1.F);
    EXPECT_NEAR(caret.InputPos.y, normalCaret.InputPos.y, 1.F);
    EXPECT_FLOAT_EQ(caret.InputLineHeight, normalCaret.InputLineHeight);
    const auto clip = editor::EditorOverlay::ClipRect(*fractional, kScene, kFractionalSize);
    const auto view = editor::EditorScenePreview::Viewport(kScene, *fractional, kFractionalSize);
    if (!view)
    {
        FAIL() << "缺少 1.5× 场景视口";
    }
    EXPECT_EQ(clip.Width, 300U);
    EXPECT_EQ(clip.Height, 180U);
    EXPECT_EQ(view->Pixels.X, clip.X);
    EXPECT_EQ(view->Pixels.Y, clip.Y);
    EXPECT_EQ(view->Pixels.Width, clip.Width);
    EXPECT_EQ(view->Pixels.Height, clip.Height);
    EXPECT_EQ(platform.Preedit(), "中文");
    EXPECT_STREQ(buffer.data(), "");
    ASSERT_EQ(Play.Play().Mode(), editor::EditorPlay::State::kEditing);
    auto* toolbar = ImGui::FindWindowByName("##MainMenuBar");
    ASSERT_NE(toolbar, nullptr);
    const auto save = ImHashStr("Save", 0, toolbar->GetID("##MenuBar"));
    // 请求真实工具栏按钮的导航激活，文本控件保持焦点直到按钮接受它。
    ImGui::ActivateItemByID(save);
    draw(900);
    EXPECT_EQ(platform.Preedit(), "中文");
    EXPECT_TRUE(documents.Workspace()->IsDirty(kRoot));
    EXPECT_EQ(readScene(), onDisk);

    dispatch(TextCompositionEvent{});
    dispatch(KeyEvent{.Physical = PhysicalKey::kS, .Logical = {}});
    ImGui::ActivateItemByID(save);
    draw(900);
    EXPECT_FALSE(documents.Workspace()->IsDirty(kRoot));
    EXPECT_NE(readScene(), onDisk);

    ASSERT_TRUE(router.StartPlay(scene, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(scene, true, {}));
    ASSERT_EQ(router.Focus(), editor::InputFocus::kGame);
    const auto pressDoor = [&](bool down, bool consumed)
    {
        dispatch(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = down, .ConsumedByIme = consumed},
                 editor::UiHit::kScene);
    };
    // 焦点转移后，先前被输入法消费的排队样本仍不得触发游戏动作。
    pressDoor(true, true);
    CheckStep(0, false, &scene);
    pressDoor(false, true);
    pressDoor(true, false);
    CheckStep(1, true, &scene);
    pressDoor(false, false);
    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(scene, Operation));
    ASSERT_TRUE(documents.Close());
}

TEST_F(LinuxEditor, PlayFocus)
{
    using editor::InputFocus;
    using editor::UiHit;
    window::Window native;
    editor::EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    editor::EditorAssetIndex assets;
    ASSERT_TRUE(assets.RefreshAuthor(*Index.Author()));
    editor::SceneDocumentSession documents(Host, assets, Project.Directory, BuiltinSceneSchema(), {});
    ASSERT_EQ(documents.OpenScene("/Game/test.scene", editor::DirtyChoice::kAsk).State,
              editor::EditorOpenState::kOpened);
    MarkUnsaved(*documents.Workspace());
    auto& scene = *documents.Play();
    editor::EditorRouter router(Desktop, platform, Play);
    ASSERT_TRUE(router.StartPlay(scene, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(scene, true, {}));
    const auto dispatch = [&](EventPayload payload, UiHit hit)
    {
        ASSERT_TRUE(
            router.Dispatch(Event{.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = std::move(payload)}, hit));
    };
    dispatch(MouseButtonEvent{.Down = true}, UiHit::kEditor);
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    dispatch(MousePositionEvent{.Position = {.X = 620, .Y = 400}}, UiHit::kScene);
    EXPECT_TRUE(platform.AnyButtonDown());
    dispatch(MouseButtonEvent{}, UiHit::kScene);
    EXPECT_FALSE(platform.AnyButtonDown());
    dispatch(GamepadButtonEvent{.Down = true}, UiHit::kScene);
    dispatch(GamepadButtonEvent{}, UiHit::kScene);
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);
    dispatch(MouseButtonEvent{.Down = true}, UiHit::kScene);
    EXPECT_EQ(router.Focus(), InputFocus::kGame);
    dispatch(MouseButtonEvent{}, UiHit::kEditor);
    auto step = Desktop.System().BeginStep(Play.Context());
    ASSERT_TRUE(step);
    EXPECT_TRUE(step->RawEvents().empty());
    ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));
    dispatch(GamepadButtonEvent{.Down = true}, UiHit::kScene);
    dispatch(GamepadButtonEvent{}, UiHit::kScene);
    step = Desktop.System().BeginStep(Play.Context());
    ASSERT_TRUE(step);
    EXPECT_EQ(step->RawEvents().size(), 2U);
    ASSERT_TRUE(Desktop.System().EndStep(Play.Context()));
    dispatch(KeyEvent{.Physical = PhysicalKey::kEscape, .Logical = {}, .Down = true}, UiHit::kScene);
    dispatch(KeyEvent{.Physical = PhysicalKey::kEscape, .Logical = {}}, UiHit::kScene);
    EXPECT_EQ(router.Focus(), InputFocus::kEditor);

    Play.Play().RequestClose(documents);
    EXPECT_TRUE(Play.Play().ConfirmingClose());
    EXPECT_EQ(Play.Step(scene, Now += std::chrono::seconds{1}), false);
    ASSERT_TRUE(Play.Play().ResolveClose(documents, editor::DirtyChoice::kCancel));
    EXPECT_FALSE(Play.Play().Closing());
    EXPECT_TRUE(documents.Workspace()->IsDirty(kRoot));

    Play.RequestStop();
    ASSERT_TRUE(Play.FinishStop(scene, Operation));
    ASSERT_TRUE(router.StartPlay(scene, Report, Now));
    ASSERT_TRUE(Play.ConfirmStartup(scene, true, {}));
    const auto title = Play.Requests().Submit(app::SetTitle{"Rejected"});
    const auto exit = Play.Requests().Submit(app::ExitGame{});
    ASSERT_TRUE(title);
    ASSERT_TRUE(exit);
    ASSERT_TRUE(Play.Play().ProcessRequests());
    EXPECT_EQ(title->State(), app::RequestState::kRejected);
    EXPECT_EQ(exit->State(), app::RequestState::kSucceeded);
    EXPECT_EQ(Play.Play().Mode(), editor::EditorPlay::State::kStopping);
    ASSERT_TRUE(Play.FinishStop(scene, Operation));
    ASSERT_TRUE(documents.Close());
}
} // namespace
} // namespace pg::input::test::play_fixture
