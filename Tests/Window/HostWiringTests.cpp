#include "../../Source/Runtime/Application/Private/FixtureGraphics.h"
#include "../Renderer/FakeFrameBackend.h"
#include "DesktopGame.h"
#include "GameHostFixture.h"
#include "GameInputAssets.h"
#include <PanguApplication.h>
#include <Result.h>
#include <array>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>

#include <WindowModule.h>

namespace pg::app
{
Result<LoopControl> OnFrame(GraphicsContext& graphics) noexcept
{
    const auto frame = graphics.Present({.A = 1});
    if (!frame)
    {
        return std::unexpected(frame.error());
    }
    return LoopControl::kContinue;
}
namespace detail
{
namespace
{
using namespace game_fixture;
TEST(HostWiring, SinglePump)
{
    std::string error;
    const auto bundle = project::ReadGameInput(Selection(fs::path{PG_INPUT_PARITY_ROOT} / "CompiledAssets"), error);
    ASSERT_TRUE(bundle) << error;
    HostFixture project;
    project.Start();
    ASSERT_TRUE(project.Run("scene", *bundle));
    const auto& driver = project.Native;
    constexpr unsigned kHostTicks = 3;
    EXPECT_EQ(driver.Pumps, kHostTicks);
    EXPECT_EQ(driver.Polls, driver.Pumps);
    EXPECT_EQ(Observed().ProgressCalls, driver.DrawableSteps);
    EXPECT_EQ(Observed().ProgressCalls, 2U);
    project.Shutdown();

    Driver fixture;
    renderer::detail::FakeFrameBackend* backend{};
    auto session = renderer::detail::RendererSessionTestAccess::Make(backend);
    DesktopGame window({.Title = "Fixture"}, fixture, fixture, session);
    const std::array queries{window::QueryWindowModule};
    ASSERT_TRUE(RunFixtureGraphics(window.FixturePlatform(), queries));
    EXPECT_EQ(fixture.Pumps, 4U);
    EXPECT_EQ(fixture.Polls, fixture.Pumps);
    EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 2U);
    EXPECT_EQ(fixture.Closed, 1U);
}
} // namespace
} // namespace detail
} // namespace pg::app
