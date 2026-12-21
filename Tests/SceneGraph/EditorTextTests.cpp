#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorScenePreview.h"
#include <EditorAssetIndex.h>
#include <InputEvent.h>
#include <Window.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <iterator>
#include <string>
#include <utility>
namespace pg::editor
{
TEST(EditorText, CompositionAndScale)
{
    window::Window native;
    EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    std::array<char, 64> buffer{};
    bool shortcutRan{};
    const auto draw = [&](unsigned width, bool expectSelection = false)
    {
        platform.NewFrame(
            {.Content = {.Width = 600, .Height = 400}, .Framebuffer = {.Width = width, .Height = width * 2 / 3}},
            0.016F);
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({300, 160});
        ImGui::Begin("Assets");
        if (ImGui::GetFrameCount() == 1)
        {
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::InputTextWithHint("##AssetSearch", "Search assets", buffer.data(), buffer.size());
        if (ImGui::GetFrameCount() > 1)
        {
            EXPECT_TRUE(ImGui::IsItemHovered());
        }
        EditorPlatform::DrawPreedit();
        if (expectSelection)
        {
            // 组合串为“中文”，选区只覆盖第一个字，坐标保持为逻辑单位。
            const auto& ime = ImGui::GetCurrentContext()->PlatformImeData;
            const auto color = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
            ImRect highlight{ImGui::GetIO().DisplaySize, {0.F, 0.F}};
            for (const auto& vertex : ImGui::GetForegroundDrawList()->VtxBuffer)
            {
                if (vertex.col == color)
                {
                    highlight.Add(vertex.pos);
                }
            }
            EXPECT_FALSE(highlight.IsInverted());
            // ImGui 会把顶点对齐到帧缓冲像素网格。
            const auto pixel = 1.F / ImGui::GetIO().DisplayFramebufferScale.x;
            EXPECT_NEAR(highlight.Min.x, ime.InputPos.x, pixel);
            EXPECT_NEAR(highlight.Min.y, ime.InputPos.y, pixel);
            EXPECT_NEAR(highlight.Max.x, ime.InputPos.x + ImGui::CalcTextSize("中").x, pixel);
            EXPECT_NEAR(highlight.Max.y, ime.InputPos.y + ime.InputLineHeight, pixel);
        }
        shortcutRan |= ImGui::IsKeyPressed(ImGuiKey_E) || ImGui::IsKeyPressed(ImGuiKey_Escape);
        ImGui::End();
        ImGui::Render();
    };
    platform.Feed({
        .Timestamp = {},
        .DeviceId = 1,
        .WindowId = 1,
        .Payload = input::MousePositionEvent{.Position = {.X = 20, .Y = 35}},
    });
    draw(600);
    draw(600);
    const auto send = [&](input::EventPayload payload)
    { platform.Feed({.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = std::move(payload)}); };
    send(input::TextCompositionEvent{"中文"});
    send(input::TextSelectionEvent{.Anchor = 0, .Caret = 3});
    for (const auto key : {input::PhysicalKey::kE, input::PhysicalKey::kEscape})
    {
        send(input::KeyEvent{.Physical = key, .Logical = {}, .Down = true, .ConsumedByIme = true});
    }
    draw(900, true);
    EXPECT_STREQ(buffer.data(), "");
    EXPECT_EQ(platform.Preedit(), "中文");
    const auto clip = EditorOverlay::ClipRect(*ImGui::GetDrawData(), {0, 0, 100, 100}, {.Width = 900, .Height = 600});
    EXPECT_EQ(clip.Width, 150U);
    send(input::TextCommitEvent{"中文"});
    draw(600);
    send(input::TextCompositionEvent{"取消"});
    send(input::TextCompositionEvent{});
    draw(900);
    EXPECT_EQ(ImGui::GetIO().DisplaySize.x, 600.F);
    EXPECT_EQ(ImGui::GetIO().DisplayFramebufferScale.x, 1.5F);
    EXPECT_EQ(ImGui::GetStyle().FontScaleDpi, 1.F);
    EXPECT_TRUE(platform.Preedit().empty());
    const std::string search(buffer.data());
    EXPECT_EQ(search, "中文");
    EXPECT_FALSE(shortcutRan);
}
TEST(EditorText, AssetSearchCompositionHidesHint)
{
    window::Window native;
    EditorPlatform platform;
    ASSERT_TRUE(platform.Open(native, {}));
    EditorPanels panels;
    const EditorAssetIndex assets;
    const auto frame = [&]
    {
        platform.NewFrame({.Content = {.Width = 1120, .Height = 720}, .Framebuffer = {.Width = 1120, .Height = 720}},
                          0.016F);
        panels.Draw(assets);
        ImGui::Render();
    };
    frame();
    frame();
    auto* panel = ImGui::FindWindowByName("Assets");
    ASSERT_NE(panel, nullptr);
    const auto start = panel->DC.CursorStartPos;
    const auto height = ImGui::GetFrameHeight();
    const auto hintVisible = [&]
    {
        const auto color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        return std::ranges::any_of(
            panel->DrawList->VtxBuffer, [&](const ImDrawVert& vertex)
            { return vertex.col == color && vertex.pos.y >= start.y && vertex.pos.y < start.y + height; });
    };
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(start.x + 10.F, start.y + (height * 0.5F));
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    const auto id = panel->GetID("##AssetSearch");
    ASSERT_EQ(ImGui::GetActiveID(), id);
    ASSERT_TRUE(hintVisible());
    const auto compose = [&](std::string text)
    {
        platform.Feed(
            {.Timestamp = {}, .DeviceId = 1, .WindowId = 1, .Payload = input::TextCompositionEvent{std::move(text)}});
        frame();
    };
    compose("zhong");
    EXPECT_FALSE(hintVisible());
    ASSERT_NE(ImGui::GetInputTextState(id), nullptr);
    EXPECT_STREQ(ImGui::GetInputTextState(id)->TextA.Data, "");
    compose("");
    EXPECT_TRUE(hintVisible());
    EXPECT_EQ(ImGui::GetActiveID(), id);
}

TEST(EditorText, LegacyLayout)
{
    constexpr auto kPath = "EditorTextLegacy.ini";
    constexpr auto kVersion = "EditorTextLegacy.ini.v2.ini";
    constexpr auto kContents = "[Window][Assets]\nPos=150,75\nSize=300,150\nCollapsed=0\n\n";
    std::filesystem::remove(kVersion);
    std::ofstream(kPath) << kContents;
    window::Window native;
    {
        EditorPlatform platform;
        ASSERT_TRUE(platform.Open(native, kPath));
        for (const auto scale : {1.5F, 1.F, 1.5F})
        {
            platform.NewFrame(
                {
                    .Content = {.Width = 600, .Height = 400},
                    .Framebuffer =
                        {
                            .Width = static_cast<unsigned>(600 * scale),
                            .Height = static_cast<unsigned>(400 * scale),
                        },
                    .Scale = scale,
                },
                0.016F);
            ImGui::Begin("Assets");
            EXPECT_EQ(ImGui::GetWindowPos().x, 100.F);
            EXPECT_EQ(ImGui::GetWindowSize().x, 200.F);
            ImGui::End();
            ImGui::Render();
        }
    }
    std::ifstream original(kPath);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>{original}, {}), kContents);
    EXPECT_TRUE(std::filesystem::exists(kVersion));
}
TEST(EditorText, SceneViewportScale)
{
    ImDrawData draw;
    draw.DisplayPos = {10, 20};
    constexpr ImVec4 kLogical{30, 70, 130, 170};
    draw.FramebufferScale = {1, 1};
    const auto unscaled = EditorScenePreview::Viewport(kLogical, draw, {.Width = 600, .Height = 400});
    if (!unscaled)
    {
        FAIL() << "100% DPI viewport is empty";
    }
    EXPECT_EQ(unscaled->Pixels.Width, 100U);
    draw.FramebufferScale = {1.5F, 1.5F};
    const auto scene = EditorScenePreview::Viewport(kLogical, draw, {.Width = 900, .Height = 600});
    if (!scene)
    {
        FAIL() << "150% DPI viewport is empty";
    }
    EXPECT_EQ(scene->Pixels.X, 30U);
    EXPECT_EQ(scene->Pixels.Y, 75U);
    EXPECT_EQ(scene->Pixels.Width, 150U);
    EXPECT_EQ(scene->Pixels.Height, 150U);
    EXPECT_NEAR(scene->View.WorldToClip.Elements.at(0), 1.F / 6.F, 1e-5F);
    EXPECT_NEAR(scene->View.WorldToClip.Elements.at(5), 0.25F, 1e-5F);
    EXPECT_NEAR(scene->View.WorldToClip.Elements.at(12), -23.F / 30.F, 1e-5F);
    EXPECT_NEAR(scene->View.WorldToClip.Elements.at(13), 0.5F, 1e-5F);
    EXPECT_FALSE(EditorScenePreview::Viewport({0, 0, 5, 5}, draw, {.Width = 900, .Height = 600}));
}
} // namespace pg::editor
