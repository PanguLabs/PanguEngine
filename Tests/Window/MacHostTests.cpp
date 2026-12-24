#include "../Input/InputFixture.h"
#include "../Renderer/FakeFrameBackend.h"
#include "DesktopDrawable.h"
#include "DesktopEvents.h"
#include "DesktopGame.h"
#include "DesktopInputFixture.h"
#include "DesktopLaunch.h"
#include "DesktopSurface.h"
#include "GameHostFixture.h"
#include "GameInputAssets.h"
#include "NativeSurface.h"
#include "NativeView.h"
#include "ProjectSelection.h"
#include <Carbon/Carbon.h> // IWYU pragma: keep
#import <Foundation/Foundation.h>
#include <InputAction.h>
#include <InputAssets.h>
#include <InputContext.h>
#include <InputManifest.h>
#include <InputMapping.h>
#include <ModuleError.h>
#include <RendererTypes.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <utility>
#include <variant>

namespace pg::input::test
{
namespace
{
using MacHost = DesktopInput;

TEST_F(MacHost, Settings)
{
    namespace fs = std::filesystem;
    using project::GameArgument;
    using enum window::Mode;

    auto linked = project::LinkedGameSelection();
    ASSERT_TRUE(linked.Owner.IsValid());
    project::ProjectSelection deployed;
    std::ifstream manifest(PG_WINDOW_RUN_JSON);
    const std::string document{std::istreambuf_iterator<char>{manifest}, {}};
    std::string error;
    ASSERT_TRUE(project::ReadDesktopSettings(document, deployed, error)) << error;
    EXPECT_EQ(linked.Window, deployed.Window);
    EXPECT_TRUE(std::ranges::equal(linked.Input.Mappings, deployed.Input.Mappings,
                                   [](const MappingAsset& left, const MappingAsset& right)
                                   { return left.Id == right.Id && left.Path == right.Path; }));
    EXPECT_TRUE(std::ranges::equal(linked.Input.InitialMappings, deployed.Input.InitialMappings,
                                   [](const MappingActivation& left, const MappingActivation& right)
                                   { return left.Id == right.Id && left.Priority == right.Priority; }));

    const std::array<GameArgument, 3> args{"--width", "560", "--windowed"};
    const auto parsed = project::ParseGameArguments(args, error);
    ASSERT_TRUE(parsed) << error;
    const auto actual = project::ResolveWindow(linked.Window, *parsed, true, error);
    ASSERT_TRUE(actual) << error;
    const window::Settings expected{
        .Title = "Mac Host",
        .Content = {.Width = 560, .Height = 600},
        .Display = kWindowed,
        .Resizable = false,
    };
    EXPECT_EQ(*actual, expected);
    const auto projectDefaults = project::ResolveWindow(linked.Window, {}, true, error);
    ASSERT_TRUE(projectDefaults);
    EXPECT_EQ(projectDefaults->Content.Width, 1280U);
    EXPECT_EQ(projectDefaults->Display, kBorderless);
    project::ProjectSelection defaults;
    ASSERT_TRUE(project::ReadDesktopSettings("{}", defaults, error));
    EXPECT_EQ(defaults.Window, window::Settings{});

    deployed.AssetRoot = linked.AssetRoot = (fs::path{PG_INPUT_PARITY_ROOT} / "CompiledAssets").generic_string();
    ASSERT_EQ(linked.Input.InitialMappings.size(), 1U);
    for (const auto* const selection : {&linked, &deployed})
    {
        const auto mappings = project::ReadGameInput(*selection, error);
        ASSERT_TRUE(mappings) << error;
        EXPECT_EQ(mappings->Mappings.size(), 2U);
        ASSERT_EQ(mappings->InitialMappings.size(), 1U);
        EXPECT_EQ(mappings->InitialMappings.front().Id, linked.Input.InitialMappings.front().Id);
    }
}

TEST_F(MacHost, PauseOrder)
{
    app::detail::DesktopEvents events;
    using enum window::EventKind;
    window::Metrics actual{.Id = Native.Actual.Id, .Focused = true, .Relative = true};
    const auto onWindow = [&](window::EventKind kind)
    { ASSERT_TRUE(events.OnWindow({.NativeGeneration = actual.Id, .Actual = actual, .Kind = kind, .Timestamp = {}})); };
    const auto sample = [&](window::detail::NativeSample value)
    { ASSERT_TRUE(events.OnMessage({.Sample = std::move(value), .Actual = actual})); };
    const auto dispatch = [&]
    {
        for (const auto& event : events.Drain())
        {
            ASSERT_TRUE(Desktop.Dispatch(event, Id));
        }
    };
    auto& system = Desktop.System();
    // NOLINTNEXTLINE(misc-include-cleaner) -- ANSI 键码由 Carbon 的聚合头导出。
    constexpr window::detail::KeySample kDown{.Code = kVK_ANSI_E, .Action = window::detail::KeyAction::kDown};
    constexpr window::detail::PointerButton kButton{.Down = true};
    constexpr window::detail::PointerMotion kMotion{.Position = {}, .Delta = {.X = 5.F}};

    sample(kDown);
    sample(kButton);
    sample(kMotion);
    actual.Focused = false;
    onWindow(kFocusLost);
    dispatch();
    ASSERT_TRUE(Desktop.CanAdvance());
    EXPECT_FALSE(Desktop.TakeClockReset());
    const auto inactive = system.BeginStep(Id);
    ASSERT_TRUE(inactive);
    EXPECT_EQ(inactive->PressCount(kInteract), 1U);
    EXPECT_EQ(inactive->Value(kLook).X, 5.F);
    const auto pointer = inactive->Changes(kPointer);
    ASSERT_EQ(pointer.size(), 2U);
    EXPECT_EQ(pointer.front().Kind, ChangeKind::kPressed);
    EXPECT_EQ(pointer.back().Reason, CancelReason::kFocusLost);
    ASSERT_TRUE(system.EndStep(Id));

    actual.Focused = true;
    onWindow(kFocusGained);
    sample(kButton);
    dispatch();
    const auto held = system.BeginStep(Id);
    ASSERT_TRUE(held);
    EXPECT_TRUE(held->Held(kPointer));
    ASSERT_TRUE(system.EndStep(Id));

    sample(kDown);
    sample(kMotion);
    actual.Focused = false;
    onWindow(kFocusLost);
    actual.Minimized = true;
    onWindow(kMinimized);
    dispatch();
    EXPECT_FALSE(Desktop.CanAdvance());
    EXPECT_FALSE(Desktop.TakeClockReset());

    actual.Minimized = false;
    onWindow(kRestored);
    actual.Focused = true;
    onWindow(kFocusGained);
    sample(kDown);
    dispatch();
    ASSERT_TRUE(Desktop.CanAdvance());
    EXPECT_TRUE(Desktop.TakeClockReset());
    EXPECT_FALSE(Desktop.TakeClockReset());
    const auto resumed = system.BeginStep(Id);
    ASSERT_TRUE(resumed);
    EXPECT_EQ(resumed->RawEvents().size(), 1U);
    EXPECT_EQ(resumed->PressCount(kInteract), 1U);
    EXPECT_EQ(resumed->Value(kLook), Axis2{});
    ASSERT_EQ(resumed->Changes().size(), 2U);
    EXPECT_EQ(resumed->Changes().front().Reason, CancelReason::kFocusLost);
    EXPECT_EQ(resumed->Changes().back().Kind, ChangeKind::kPressed);
    ASSERT_TRUE(system.EndStep(Id));
}

class BusyCloseDriver final : public app::detail::GameWindowDriver
{
public:
    explicit BusyCloseDriver(const renderer::detail::FakeFrameBackend& backend) noexcept
        : Backend(backend)
    {
    }
    Status Open(const window::Settings& /*settings*/, app::detail::DesktopEvents& /*events*/) override
    {
        __autoreleasing NSObject* marker = [NSObject new];
        StartupMarker = marker;
        EXPECT_TRUE(StartupMarker != nil);
        return {};
    }
    Status Pump(app::detail::DesktopEvents& /*events*/) override
    {
        EXPECT_TRUE(FrameMarker == nil);
        __autoreleasing NSObject* marker = [NSObject new];
        FrameMarker = marker;
        ++Pumps;
        return {};
    }
    Status Wait() override { return {}; }
    Status Apply(std::uint64_t token, const window::Control& control) override
    {
        using renderer::detail::BackendCall;
        using renderer::detail::BackendEvent;
        EXPECT_EQ(token, 0U);
        const auto* relative = std::get_if<window::RelativeMouse>(&control);
        if (relative != nullptr)
        {
            EXPECT_FALSE(relative->Enabled);
            EXPECT_EQ(
                std::ranges::count(Backend.Observations().Events, BackendCall::kRetireSurface, &BackendEvent::Call), 0);
            Actual.Relative = relative->Enabled;
        }
        return {};
    }
    [[nodiscard]] window::Metrics Current() const noexcept override { return Actual; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {.Relative = true}; }
    Result<app::detail::Drawable> Borrow() override
    {
        EXPECT_TRUE(FrameMarker != nil);
        // 第一轮走等待分支，下一轮 Pump 检查上一轮的自动释放对象。
        constexpr renderer::PixelSize kVisibleSize{.Width = 800, .Height = 600};
        return app::detail::Drawable{
            .Surface = renderer::NativeSurface{renderer::MetalSurface{}},
            .Size = Pumps == 1 ? renderer::PixelSize{} : kVisibleSize,
        };
    }
    Status Close() override
    {
        using renderer::detail::BackendCall;
        using renderer::detail::BackendEvent;
        EXPECT_TRUE(FrameMarker == nil);
        __autoreleasing NSObject* marker = [NSObject new];
        ShutdownMarker = marker;
        EXPECT_TRUE(ShutdownMarker != nil);
        EXPECT_FALSE(Actual.Relative);
        const auto& history = Backend.Observations().Events;
        EXPECT_EQ(std::ranges::count(history, BackendCall::kRetireSurface, &BackendEvent::Call), 2);
        EXPECT_FALSE(history.empty());
        if (!history.empty())
        {
            EXPECT_EQ(history.back().Call, BackendCall::kClose);
            EXPECT_FALSE(history.back().Surface.IsValid());
        }
        if (++Attempts == 1)
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
        }
        return {};
    }

    [[nodiscard]] unsigned CloseAttempts() const noexcept { return Attempts; }
    [[nodiscard]] bool Drained() const noexcept { return StartupMarker == nil && ShutdownMarker == nil; }

private:
    const renderer::detail::FakeFrameBackend& Backend;
    window::Metrics Actual{.Id = 1, .Focused = true, .Relative = true};
    unsigned Attempts{};
    unsigned Pumps{};
    __weak NSObject* StartupMarker{};
    __weak NSObject* FrameMarker{};
    __weak NSObject* ShutdownMarker{};
};

TEST_F(MacHost, BusyClose)
{
    using namespace app::detail;
    using namespace app::detail::game_fixture;
    const window::Window closed;
    const auto unavailable = BorrowDrawable(closed);
    ASSERT_FALSE(unavailable);
    EXPECT_EQ(unavailable.error(),
              renderer::MakeRendererError(renderer::RendererStage::kAttach, renderer::RendererError::kInvalidSurface));

    HostFixture fixture;
    fixture.Start();
    renderer::detail::FakeFrameBackend* backend{};
    auto session = renderer::detail::RendererSessionTestAccess::Make(backend);
    backend->Controls().NextRetireError =
        renderer::MakeRendererError(renderer::RendererStage::kDrain, renderer::RendererError::kBusy);
    BusyCloseDriver driver(*backend);
    app::detail::DesktopGame game({.Title = "Fixture"}, driver, fixture.Native, session);
    // 外层池保持有效，让测试区分局部池排空和整个测试退出。
    @autoreleasepool
    {
        EXPECT_TRUE(game.Run(fixture.Host, kOwner, "fixture", "clear", {}, nullptr, {}));
        EXPECT_TRUE(driver.Drained());
    }
    EXPECT_EQ(driver.CloseAttempts(), 2U);
    EXPECT_EQ(Observed().Stops, 1U);
    fixture.Shutdown();
}
} // namespace
} // namespace pg::input::test
