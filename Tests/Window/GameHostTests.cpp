#include "../Renderer/FakeFrameBackend.h"
#include "DesktopGame.h"
#include "GameHostFixture.h"
#include "GameInputAssets.h"
#include <Error.h>
#include <RendererTypes.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <string>
#include <string_view>
#include <vector>

namespace pg::app::detail
{
namespace
{
using namespace game_fixture;
TEST(DesktopGame, RetireAndCloseDeviceLossBeforeWindowDestruction)
{
    HostFixture fixture;
    fixture.Start();
    renderer::detail::FakeFrameBackend* backend{};
    auto session = renderer::detail::RendererSessionTestAccess::Make(backend);
    constexpr NativeErrorCode kRetire{.Source = NativeErrorSourceId{7}, .Value = -61};
    constexpr NativeErrorCode kClose{.Source = NativeErrorSourceId{7}, .Value = -62};
    backend->Controls().LostDuringRetire = kRetire;
    backend->Controls().LostDuringClose = kClose;
    fixture.Native.LostBackend = backend;
    fixture.Native.LostSession = &session;
    fixture.Native.BusyClose = true;
    DesktopGame game({.Title = "Fixture"}, fixture.Native, fixture.Native, session);
    const renderer::RendererOpenDesc desc{};
    const auto result = game.Run(fixture.Host, kOwner, "fixture", "clear", desc, nullptr, {});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(), renderer::MakeRendererError(renderer::RendererStage::kDrain,
                                                          renderer::RendererError::kDeviceLost, kRetire));
    EXPECT_EQ(fixture.Native.Closed, 1U);
    EXPECT_EQ(Observed().Stops, 1U);
    fixture.Shutdown();
}
TEST(DesktopGame, DeploymentOnly)
{
    const fs::path source{PG_INPUT_PARITY_ROOT};
    const auto root = fs::absolute("Deployment/CompiledAssets");
    const auto selection = Selection(root);
    std::string error;
    std::vector<std::string> readPaths;
    const auto observe = [&](std::string_view path) { readPaths.emplace_back(path); };
    ASSERT_TRUE(project::ReadGameInput({}, error, observe));
    EXPECT_TRUE(readPaths.empty());
    fs::create_directories(root);
    fs::copy(source / "Assets", root.parent_path() / "Assets",
             fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    const auto inactive = root / "Input/02000000000000000000000000000000.input.recipe";
    HostFixture fixture;
    fixture.Start();
    auto invalid = project::ReadGameInput(Selection(source / "CompiledAssets"), error);
    ASSERT_TRUE(invalid);
    auto& inactiveMapping = invalid->Mappings.back();
    inactiveMapping.Bindings = invalid->Mappings.front().Bindings;
    inactiveMapping.Bindings.front().Action.Key = "game.unknown";
    EXPECT_FALSE(fixture.Run("scene", *invalid));
    EXPECT_EQ(Observed().Starts, 0U);
    EXPECT_EQ(fixture.Native.Pumps, 0U);
    EXPECT_FALSE(project::ReadGameInput(Selection(source / "Assets"), error));
    EXPECT_TRUE(error.contains("Input/index.json"));
    for (int const fault : {0, 1, 2})
    {
        fs::copy(source / "CompiledAssets", root, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        ASSERT_TRUE(project::ReadGameInput(selection, error)) << error;
        if (fault == 0)
        {
            fs::remove(inactive);
        }
        if (fault == 1)
        {
            fs::copy_file(root / "Input/01000000000000000000000000000000.input.recipe", inactive,
                          fs::copy_options::overwrite_existing);
        }
        if (fault == 2)
        {
            std::ofstream(inactive, std::ios::binary) << "bad";
        }
        readPaths.clear();
        const auto bundle = project::ReadGameInput(selection, error, observe);
        if (bundle)
        {
            EXPECT_FALSE(fixture.Run("scene", *bundle));
        }
        EXPECT_FALSE(bundle);
        EXPECT_EQ(Observed().Starts, 0U);
        EXPECT_EQ(Observed().WorldStarts, 0U);
        ASSERT_FALSE(readPaths.empty());
        EXPECT_EQ(readPaths.front(), "Input/index.json");
        EXPECT_EQ(std::ranges::count_if(readPaths, [](const auto& path) { return path.ends_with(".input.json"); }), 0);
        EXPECT_NE(error.find("02000000000000000000000000000000"), std::string::npos) << error;
    }
    fixture.Shutdown();
}
TEST(DesktopGame, OneStepPerFrame)
{
    std::string error;
    const auto bundle = project::ReadGameInput(Selection(fs::path{PG_INPUT_PARITY_ROOT} / "CompiledAssets"), error);
    ASSERT_TRUE(bundle) << error;
    for (const std::string_view mode :
         {"scene", "reject", "clear", "triangle", "indexed-mesh", "mesh-transform", "error"})
    {
        SCOPED_TRACE(mode);
        HostFixture fixture;
        fixture.Start();
        fixture.Native.BusyClose = mode == "scene";
        const auto result = fixture.Run(mode, *bundle);
        EXPECT_EQ(result.has_value(), mode != "reject" && mode != "error");
        EXPECT_EQ(Observed().Stops, mode == "reject" ? 0U : 1U);
        EXPECT_EQ(Observed().Frames, mode == "reject" ? 0U : 1U);
        EXPECT_EQ(Observed().WorldStarts, mode == "scene" ? 1U : 0U);
        EXPECT_EQ(fixture.Native.Closed, mode == "reject" ? 0U : 1U);
        if (mode == "scene")
        {
            EXPECT_EQ(Observed().Count, 2U);
            EXPECT_EQ(Observed().ProgressCalls, fixture.Native.DrawableSteps);
            EXPECT_EQ(Observed().ProgressCalls, 2U);
            EXPECT_EQ(fixture.Native.Waits, 1U);
            EXPECT_EQ(fixture.Native.Polls, 3U);
        }
        fixture.Shutdown();
    }
}
} // namespace
} // namespace pg::app::detail
