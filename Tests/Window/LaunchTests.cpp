#include "DesktopLaunch.h"
#include "ProjectSelection.h"
#include <WindowTypes.h>
#include <array>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <string_view>

namespace pg::project
{
namespace
{
TEST(WindowLaunch, Precedence)
{
    const window::Settings project{
        .Title = "标题",
        .Content = {.Width = 1280, .Height = 720},
        .Display = window::Mode::kWindowed,
        .Resizable = false,
    };
    std::string error;
    const std::array<std::wstring_view, 7> arguments{
        L"--project", L"--project-name", L"--scene", L"场景 名", L"--height", L"600", L"--fullscreen",
    };
    const auto args = ParseGameArguments(arguments, error);
    ASSERT_TRUE(args) << error;
    EXPECT_EQ(args->Project, L"--project-name");
    EXPECT_EQ(args->Scene, L"场景 名");
    const auto resolved = ResolveWindow(project, *args, true, error);
    ASSERT_TRUE(resolved) << error;
    const auto& actual = *resolved;
    EXPECT_EQ(actual.Content, (window::Extent{1280, 600}));
    EXPECT_FALSE(actual.Resizable);
    EXPECT_EQ(actual.Display, window::Mode::kBorderless);
    EXPECT_EQ(*ResolveWindow(project, {}, true, error), project);
    EXPECT_EQ(ResolveWindow(project, *args, false, error)->Display, window::Mode::kWindowed);
    EXPECT_FALSE(error.empty());
}

TEST(WindowLaunch, InvalidFields)
{
    std::string error;
    for (const auto* value : {L"0", L"-1", L"2.5", L"2147483648", L"", L"--fullscreen"})
    {
        const std::array<std::wstring_view, 2> args{L"--width", value};
        EXPECT_FALSE(ParseGameArguments(args, error));
        EXPECT_NE(error.find("width"), std::string::npos);
    }
    for (const auto* flag : {L"--fullscreen", L"--windowed", L"--borderless"})
    {
        const std::array<std::wstring_view, 2> args{L"--fullscreen", flag};
        EXPECT_FALSE(ParseGameArguments(args, error));
    }
    const std::array<std::wstring_view, 2> missing{L"--project", L"--fullscreen"};
    EXPECT_FALSE(ParseGameArguments(missing, error));
    const std::array<std::wstring_view, 1> empty{L"--height"};
    EXPECT_FALSE(ParseGameArguments(empty, error));
    const std::array<std::wstring_view, 4> duplicate{L"--width", L"1", L"--width", L"2"};
    EXPECT_FALSE(ParseGameArguments(duplicate, error));
    auto invalidProject = window::Settings{};
    invalidProject.Content.Width = 0;
    GameArguments override;
    override.Width = 800;
    EXPECT_FALSE(ResolveWindow(invalidProject, override, true, error));
}

TEST(WindowLaunch, RoundTrip)
{
    const auto linked = LinkedGameSelection();
    ProjectSelection deployed;
    std::string error;
    ASSERT_TRUE(ReadDesktopSettings("{}", deployed, error)) << error;
    EXPECT_EQ(deployed.Window, (window::Settings{"Pangu Application", {720, 480}, window::Mode::kWindowed, true}));
    std::ifstream input{PG_WINDOW_RUN_JSON};
    ASSERT_TRUE(input);
    const std::string package{std::istreambuf_iterator<char>{input}, {}};
    ASSERT_TRUE(ReadDesktopSettings(package, deployed, error)) << error;
    EXPECT_EQ(linked.Window, deployed.Window);
    EXPECT_EQ(linked.Window.Title, "项目 \"标题\" $<CONFIG>");
    ASSERT_EQ(linked.Input.InitialMappings.size(), 2U);
    EXPECT_EQ(linked.Input.InitialMappings.at(0).Priority, -7);
    ASSERT_EQ(deployed.Input.InitialMappings.size(), 2U);
    EXPECT_EQ(deployed.Input.InitialMappings.front().Id, linked.Input.InitialMappings.front().Id);
    ASSERT_EQ(deployed.Input.Mappings.size(), 2U);
    ASSERT_EQ(linked.Input.Mappings.size(), 2U);
    EXPECT_EQ(deployed.Input.Mappings.front().Path, "second.input.json");
    EXPECT_EQ(deployed.Input.Mappings.back().Path, "输入/主 映射.input.json");
    EXPECT_EQ(linked.Input.InitialMappings.front().Id, linked.Input.Mappings.back().Id);
    EXPECT_EQ(deployed.Input.InitialMappings.back().Id, deployed.Input.Mappings.front().Id);
    EXPECT_EQ(deployed.Input.Mappings.front().Path, linked.Input.Mappings.front().Path);
    EXPECT_EQ(deployed.Input.Mappings.front().Id, linked.Input.Mappings.front().Id);
    EXPECT_EQ(deployed.Input.InitialMappings.front().Priority, linked.Input.InitialMappings.front().Priority);
}
} // namespace
} // namespace pg::project
