#include "../Input/InputFixture.h"
#include "../Renderer/FakeFrameBackend.h"
#include "DesktopDrawable.h"
#include "DesktopEvents.h"
#include "DesktopGame.h"
#include "DesktopInputFixture.h"
#include "DesktopLaunch.h"
#include "DesktopSurface.h"
#include "FrameBackend.h"
#include "GameHostFixture.h"
#include "NativeSurface.h"
#include <InputAction.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <utility>

namespace pg::app::detail
{
namespace
{
TEST(WaylandDrawable, BorrowRequiresLiveWindow)
{
    const window::Window closed;
    const auto result = BorrowDrawable(closed);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error(),
              renderer::MakeRendererError(renderer::RendererStage::kAttach, renderer::RendererError::kInvalidSurface));
}

class WaylandTestDriver final : public GameWindowDriver
{
public:
    void DelayFrame(unsigned waits, bool close)
    {
        PendingWaits = waits;
        CloseWhileWaiting = close;
    }
    [[nodiscard]] unsigned WaitCount() const noexcept { return Waits; }
    [[nodiscard]] unsigned CloseCount() const noexcept { return Closes; }
    Status Open(const window::Settings& /*settings*/, DesktopEvents& /*events*/) override { return {}; }
    Status Pump(DesktopEvents& events) override
    {
        if (CloseWhileWaiting && Waits != 0)
        {
            return events.OnWindow({
                .NativeGeneration = kMetrics.Id,
                .Actual = kMetrics,
                .Kind = window::EventKind::kCloseRequested,
                .Timestamp = {},
            });
        }
        // 若恢复路径回归，测试能结束并返回错误。
        return ++Pumps <= 6 ? Status{}
                            : std::unexpected(renderer::MakeRendererError(renderer::RendererStage::kDrain,
                                                                          renderer::RendererError::kInvalidState));
    }
    Status Wait() override
    {
        ++Waits;
        return {};
    }
    Status Close() override
    {
        ++Closes;
        return {};
    }
    Result<Drawable> Borrow() override
    {
        const renderer::WaylandSurface surface{
            .Context = this,
            .FramePending =
                [](const void* context) noexcept
            {
                const auto& driver = *static_cast<const WaylandTestDriver*>(context);
                return driver.Waits < driver.PendingWaits;
            },
        };
        return Drawable{
            .Surface = renderer::NativeSurface{surface},
            .Size = kSize,
        };
    }
    Status Apply(std::uint64_t /*token*/, const window::Control& /*command*/) override { return {}; }
    [[nodiscard]] window::Metrics Current() const noexcept override { return kMetrics; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {}; }

private:
    static constexpr window::Metrics kMetrics{.Id = 1, .Framebuffer = {.Width = 640, .Height = 480}, .Focused = true};
    static constexpr renderer::PixelSize kSize{
        .Width = kMetrics.Framebuffer.Width,
        .Height = kMetrics.Framebuffer.Height,
    };
    unsigned PendingWaits{};
    bool CloseWhileWaiting{};
    unsigned Pumps{};
    unsigned Waits{};
    unsigned Closes{};
};

TEST(WaylandGameHost, FrameWaitPumpsUntilReadyOrClosed)
{
    for (const bool close : {false, true})
    {
        game_fixture::HostFixture fixture;
        fixture.Start();
        renderer::detail::FakeFrameBackend* backend{};
        auto session = renderer::detail::RendererSessionTestAccess::Make(backend);
        WaylandTestDriver driver;
        driver.DelayFrame(2, close);
        DesktopGame game({.Title = "Frame pacing"}, driver, fixture.Native, session);
        // scene 夹具在第二个模拟步自行退出。等帧期间关闭不应启动任何一步。
        const scene::SceneRecipe recipe{};
        EXPECT_TRUE(game.Run(fixture.Host, game_fixture::kOwner, "fixture", "scene", {}, &recipe, {}));
        EXPECT_EQ(driver.WaitCount(), close ? 1U : 2U);
        EXPECT_EQ(driver.CloseCount(), 1U);
        EXPECT_EQ(game_fixture::Observed().ProgressCalls, close ? 0U : 2U);
        EXPECT_EQ(backend->Observations().SuccessfulSubmissions, close ? 0U : 1U);
        fixture.Shutdown();
    }
}

TEST(WaylandGameHost, GameRetriesRetirementInNextFrame)
{
    using renderer::detail::BackendCall;
    using renderer::detail::BackendEvent;
    using renderer::detail::FakeFrameBackend;
    using renderer::detail::PresentResult;
    using renderer::detail::RendererSessionTestAccess;
    for (const std::string_view mode : {"retirement", "retirement-handled"})
    {
        game_fixture::HostFixture fixture;
        fixture.Start();
        FakeFrameBackend* backend{};
        auto session = RendererSessionTestAccess::Make(backend);
        backend->Controls().NextPresent = PresentResult::kReattach;
        backend->Controls().NextRetireError =
            renderer::MakeRendererError(renderer::RendererStage::kDrain, renderer::RendererError::kNativeFailure);

        WaylandTestDriver driver;
        DesktopGame game({.Title = "Retirement retry"}, driver, fixture.Native, session);
        EXPECT_TRUE(game.Run(fixture.Host, game_fixture::kOwner, "fixture", mode, {}, nullptr, {}));
        EXPECT_EQ(driver.WaitCount(), 1U);
        EXPECT_EQ(driver.CloseCount(), 1U);
        const auto& events = backend->Observations().Events;
        EXPECT_EQ(std::ranges::count(events, BackendCall::kPresent, &BackendEvent::Call), 2);
        EXPECT_EQ(std::ranges::count(events, BackendCall::kRetireSurface, &BackendEvent::Call), 3);
        fixture.Shutdown();
    }
}
} // namespace
} // namespace pg::app::detail

namespace pg::project
{
namespace
{
TEST(WaylandLaunch, NativeGameArguments)
{
    const std::array<GameArgument, 7> arguments{
        "--project", "项目/Project.toml", "--scene", "场景 一", "--width", "560", "--windowed",
    };
    std::string error;
    const auto parsed = ParseGameArguments(arguments, error);
    ASSERT_TRUE(parsed) << error;
    EXPECT_EQ(parsed->Project.native(), "项目/Project.toml");
    EXPECT_EQ(parsed->Scene.native(), "场景 一");
    EXPECT_EQ(parsed->Width, 560U);
    EXPECT_EQ(parsed->Display, window::Mode::kWindowed);
}
} // namespace
} // namespace pg::project

namespace pg::input::test
{
namespace
{
using WaylandHost = DesktopInput;

TEST_F(WaylandHost, PauseAndRetire)
{
    using app::detail::DesktopSurface;
    using app::detail::Drawable;
    using renderer::detail::BackendCall;
    using renderer::detail::FakeFrameBackend;
    using renderer::detail::RendererSessionTestAccess;
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    bool busy{};
    DesktopSurface surface(session,
                           [&](renderer::SurfaceId id) -> Status
                           {
                               if (std::exchange(busy, false))
                               {
                                   return std::unexpected(renderer::MakeRendererError(renderer::RendererStage::kDrain,
                                                                                      renderer::RendererError::kBusy));
                               }
                               return session.Detach(id);
                           });
    const Drawable drawable{
        .Surface = renderer::NativeSurface{renderer::WaylandSurface{}},
        .Size = {.Width = 720, .Height = 480},
    };
    ASSERT_TRUE(surface.Sync(drawable, 1));
    auto& system = Desktop.System();
    const KeyEvent down{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true};
    Send(down);
    Send(MouseButtonEvent{.Down = true}, 2);
    const auto held = system.BeginStep(Id);
    ASSERT_TRUE(held);
    ASSERT_TRUE(held->Held(kInteract));
    ASSERT_TRUE(held->Held(kPointer));
    ASSERT_TRUE(system.EndStep(Id));

    Window(window::EventKind::kCaptureLost);
    Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = false});
    Send(down);
    Send(MouseMotionEvent{{.X = 5.F}}, 2);
    Window(window::EventKind::kFocusLost);
    Window(window::EventKind::kFocusGained);
    ASSERT_TRUE(Desktop.CanAdvance());
    EXPECT_FALSE(Desktop.TakeClockReset());
    const auto unfocused = system.BeginStep(Id);
    ASSERT_TRUE(unfocused);
    EXPECT_EQ(unfocused->PressCount(kInteract), 1U);
    EXPECT_EQ(unfocused->Value(kLook).X, 5.F);
    ASSERT_FALSE(unfocused->Changes().empty());
    EXPECT_EQ(unfocused->Changes().front().Reason, CancelReason::kCaptureLost);
    ASSERT_TRUE(system.EndStep(Id));

    // 先让模拟步消费持续动作，再在同一个消息批次内派发取消和挂起。
    Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = false});
    Send(MouseButtonEvent{.Down = false}, 2);
    Send(down);
    Send(MouseButtonEvent{.Down = true}, 2);
    const auto active = system.BeginStep(Id);
    ASSERT_TRUE(active);
    ASSERT_TRUE(active->Held(kInteract));
    ASSERT_TRUE(active->Held(kPointer));
    ASSERT_TRUE(system.EndStep(Id));
    Window(window::EventKind::kCaptureLost);
    Send(MouseMotionEvent{{.X = 12.F}}, 2);
    Window(window::EventKind::kFocusLost);
    Window(window::EventKind::kMinimized);
    EXPECT_FALSE(Desktop.CanAdvance());
    EXPECT_FALSE(Desktop.TakeClockReset());

    auto zero = drawable;
    zero.Size = {};
    busy = true;
    const auto original = surface.Attached();
    const auto deferred = surface.Sync(zero, 2);
    ASSERT_FALSE(deferred);
    EXPECT_EQ(renderer::GetRendererCause(deferred.error()), renderer::RendererError::kBusy);
    ASSERT_TRUE(surface.Retire(1));
    ASSERT_TRUE(surface.Sync(drawable, 1));
    EXPECT_EQ(surface.Attached(), original);
    ASSERT_TRUE(surface.Sync(zero, 2));
    EXPECT_FALSE(surface.Attached().IsValid());

    Window(window::EventKind::kRestored);
    Window(window::EventKind::kFocusGained);
    ASSERT_TRUE(Desktop.CanAdvance());
    EXPECT_TRUE(Desktop.TakeClockReset());
    EXPECT_FALSE(Desktop.TakeClockReset());
    const auto resumed = system.BeginStep(Id);
    ASSERT_TRUE(resumed);
    EXPECT_TRUE(resumed->RawEvents().empty());
    EXPECT_EQ(resumed->Value(kLook), Axis2{});
    ASSERT_EQ(resumed->Changes().size(), 2U);
    EXPECT_EQ(resumed->Changes().front().Reason, CancelReason::kCaptureLost);
    EXPECT_EQ(resumed->Changes().back().Reason, CancelReason::kFocusLost);
    ASSERT_TRUE(system.EndStep(Id));
    const auto next = system.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Changes().empty());
    ASSERT_TRUE(system.EndStep(Id));

    ASSERT_TRUE(surface.Sync(drawable, 2));
    EXPECT_GT(surface.Attached(), original);
    unsigned closed{};
    const auto close = [&] -> Status
    {
        EXPECT_FALSE(surface.Attached().IsValid());
        EXPECT_EQ(backend->Observations().Events.back().Call, BackendCall::kRetireSurface);
        ++closed;
        return {};
    };
    ASSERT_TRUE(surface.TryClose(false, close));
    busy = true;
    EXPECT_FALSE(surface.TryClose(true, close));
    EXPECT_EQ(closed, 0U);
    ASSERT_TRUE(surface.TryClose(true, close));
    EXPECT_EQ(closed, 1U);
    ASSERT_TRUE(session.Close());
}
} // namespace
} // namespace pg::input::test
