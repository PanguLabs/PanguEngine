#include "Configuration.h"
#include "WindowState.h"
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <libdecor.h>
#include <limits>
#include <optional>
#include <vector>

namespace pg::window::detail
{
namespace
{
constexpr Extent kWindowed{.Width = 720, .Height = 480};
constexpr Extent kFractional{.Width = 1080, .Height = 720};

class RecordingSink final : public EventSink
{
public:
    [[nodiscard]] Status OnWindow(const WindowEvent& event) override
    {
        Events.push_back(event);
        return {};
    }

    std::vector<WindowEvent> Events;
};

void Configure(WindowState& state, int width, int height, std::optional<libdecor_window_state> flags)
{
    // 公开的 libdecor getter 遇到任一零建议轴时返回 false。
    const auto content = state.ConfigurationContent(ContentSuggestion(width != 0 && height != 0, width, height), flags);
    state.CommitConfiguration(content, flags, [] {});
}

TEST(WaylandMetrics, SuspendAndResumePublishAfterCommit)
{
    WindowState state;
    Configure(state, 640, 480, LIBDECOR_WINDOW_STATE_NONE);
    const Extent original{.Width = 640, .Height = 480};
    const auto suspend = state.ConfigurationContent(std::nullopt, LIBDECOR_WINDOW_STATE_SUSPENDED);
    state.CommitConfiguration(suspend, LIBDECOR_WINDOW_STATE_SUSPENDED,
                              [&] { EXPECT_EQ(state.Events.Actual.Framebuffer, original); });
    EXPECT_EQ(state.Events.Actual.Framebuffer, Extent{});
    Configure(state, 800, 480, std::nullopt);
    const Extent resized{.Width = 800, .Height = 480};
    EXPECT_EQ(state.Events.Actual.Content, resized);
    EXPECT_EQ(state.Events.Actual.Framebuffer, Extent{});
    const auto resume = state.ConfigurationContent(std::nullopt, LIBDECOR_WINDOW_STATE_NONE);
    state.CommitConfiguration(resume, LIBDECOR_WINDOW_STATE_NONE,
                              [&] { EXPECT_EQ(state.Events.Actual.Framebuffer, Extent{}); });
    EXPECT_EQ(state.Events.Actual.Framebuffer, resized);
}

TEST(WaylandMetrics, FloatingSizeSurvivesManagedConfigurations)
{
    constexpr Extent kManaged{.Width = 1280, .Height = 720};
    for (const auto managed : {LIBDECOR_WINDOW_STATE_MAXIMIZED, LIBDECOR_WINDOW_STATE_TILED_LEFT})
    {
        SCOPED_TRACE(managed);
        WindowState state;
        Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_NONE);
        Configure(state, 1280, 720, managed);
        EXPECT_EQ(state.Events.Actual.Content, kManaged);
        EXPECT_EQ(state.WindowedContent, kWindowed);
        Configure(state, 0, 0, std::nullopt);
        EXPECT_EQ(state.Events.Actual.Content, kManaged);
        EXPECT_EQ(state.WindowedContent, kWindowed);
        Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_NONE);
        EXPECT_EQ(state.Events.Actual.Content, kWindowed);
        EXPECT_EQ(state.WindowedContent, kWindowed);

        Configure(state, 1280, 720, managed);
        Configure(state, 640, 480, LIBDECOR_WINDOW_STATE_NONE);
        constexpr Extent kSuggested{.Width = 640, .Height = 480};
        EXPECT_EQ(state.Events.Actual.Content, kSuggested);
        EXPECT_EQ(state.WindowedContent, kSuggested);
    }
}

TEST(WaylandMetrics, LastOutputLeaveDoesNotSynthesizeSuspension)
{
    WindowState state;
    Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_ACTIVE);
    auto& first = state.Outputs[17];
    auto& second = state.Outputs[18];
    EXPECT_FALSE(state.OutsideOutputs);
    state.SetOutputEntered(first, true);
    state.SetOutputEntered(second, true);
    state.SetOutputEntered(first, false);
    EXPECT_FALSE(state.OutsideOutputs);
    state.SetOutputEntered(second, false);
    EXPECT_TRUE(state.OutsideOutputs);
    EXPECT_FALSE(state.Events.Actual.Minimized);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kWindowed);
    state.SetOutputEntered(first, true);
    EXPECT_FALSE(state.OutsideOutputs);
    constexpr auto kRegistry = WindowState::RegistryCallbacks(nullptr);
    kRegistry.global_remove(&state, nullptr, 17);
    EXPECT_TRUE(state.OutsideOutputs);
}

TEST(WaylandMetrics, Configure)
{
    RecordingSink sink;
    WindowState state;
    state.Events.Sink = &sink;
    state.WindowedContent = kWindowed;
    state.FractionalScale = 180;
    state.UpdateScale();
    EXPECT_EQ(state.Events.Actual.Framebuffer, Extent{});
    Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_ACTIVE);
    EXPECT_EQ(state.Events.Actual.Content, kWindowed);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kFractional);
    EXPECT_FLOAT_EQ(state.Events.Actual.Scale, 1.5F);
    EXPECT_FALSE(state.Events.Actual.Focused);
    state.SetKeyboardEntered(true);
    EXPECT_TRUE(state.Events.Actual.Focused);

    WindowState reverse;
    Configure(reverse, 720, 480, LIBDECOR_WINDOW_STATE_ACTIVE);
    reverse.FractionalScale = 180;
    reverse.UpdateScale();
    EXPECT_EQ(reverse.Events.Actual.Content, state.Events.Actual.Content);
    EXPECT_EQ(reverse.Events.Actual.Framebuffer, state.Events.Actual.Framebuffer);
    EXPECT_FLOAT_EQ(reverse.Events.Actual.Scale, state.Events.Actual.Scale);

    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_NONE);
    EXPECT_TRUE(state.Events.Actual.Focused);
    EXPECT_FALSE(state.Events.Actual.Minimized);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kFractional);
    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_SUSPENDED);
    EXPECT_TRUE(state.Events.Actual.Focused);
    EXPECT_TRUE(state.Events.Actual.Minimized);
    EXPECT_EQ(state.Events.Actual.Content, kWindowed);
    EXPECT_EQ(state.Events.Actual.Framebuffer, Extent{});
    Configure(state, 801, 480, std::nullopt);
    constexpr Extent kResized{.Width = 801, .Height = 480};
    EXPECT_EQ(state.Events.Actual.Content, kResized);
    EXPECT_EQ(state.Events.Actual.Framebuffer, Extent{});
    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_NONE);
    EXPECT_FALSE(state.Events.Actual.Minimized);
    EXPECT_EQ(state.Events.Actual.Framebuffer, (Extent{.Width = 1202, .Height = 720}));
    EXPECT_TRUE(state.Events.Actual.Focused);
    state.SetKeyboardEntered(false);
    EXPECT_FALSE(state.Events.Actual.Focused);

    state.FractionalScale.reset();
    state.Outputs.try_emplace(17, WindowOutput{.Proxy = {}, .Scale = 2, .Entered = true});
    state.Outputs.try_emplace(18, WindowOutput{.Proxy = {}, .Scale = 3, .Entered = false});
    state.UpdateScale();
    EXPECT_EQ(state.Events.Actual.Framebuffer, (Extent{.Width = 1602, .Height = 960}));
    EXPECT_FLOAT_EQ(state.Events.Actual.Scale, 2.0F);
    const auto registry = WindowState::RegistryCallbacks(nullptr);
    registry.global_remove(&state, nullptr, 17);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kResized);
    EXPECT_FLOAT_EQ(state.Events.Actual.Scale, 1.0F);

    // libdecor 0.2.2 无法提供一轴为零的建议尺寸。该结果按无尺寸建议处理。
    Configure(state, 910, 0, LIBDECOR_WINDOW_STATE_NONE);
    EXPECT_EQ(state.Events.Actual.Content, kResized);

    state.FractionalScale = std::numeric_limits<std::uint32_t>::max();
    state.UpdateScale();
    EXPECT_FALSE(state.Events.TakeResult());
    EXPECT_EQ(state.Events.Actual.Content, kResized);
    EXPECT_EQ(state.Events.Actual.Framebuffer, kResized);
    EXPECT_FLOAT_EQ(state.Events.Actual.Scale, 1.0F);
}

TEST(WaylandMetrics, ModeAck)
{
    RecordingSink sink;
    WindowState state;
    state.Events.Sink = &sink;
    state.Events.Actual.Id = 3;
    Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_NONE);
    const auto now = std::chrono::steady_clock::now();
    const auto fullscreen = state.BeginModeChange(41, Mode::kBorderless, now);
    ASSERT_TRUE(fullscreen);
    EXPECT_TRUE(*fullscreen);
    EXPECT_FALSE(state.ValidateResize(kWindowed));
    sink.Events.clear();
    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_ACTIVE);
    EXPECT_EQ(state.Events.Actual.Display, Mode::kWindowed);
    for (const auto& event : sink.Events)
    {
        EXPECT_FALSE(event.Ack);
    }

    Configure(state, 1920, 1080, LIBDECOR_WINDOW_STATE_FULLSCREEN);
    ASSERT_FALSE(sink.Events.empty());
    const auto entered = sink.Events.back().Ack.value_or(Confirmation{});
    EXPECT_EQ(entered.Token, 41U);
    EXPECT_EQ(entered.Outcome, Outcome::kSucceeded);
    EXPECT_EQ(entered.Actual.Display, Mode::kBorderless);
    EXPECT_EQ(entered.Actual.Content, (Extent{.Width = 1920, .Height = 1080}));
    EXPECT_EQ(state.WindowedContent, kWindowed);

    const auto windowed = state.BeginModeChange(42, Mode::kWindowed, now);
    ASSERT_TRUE(windowed);
    EXPECT_TRUE(*windowed);
    EXPECT_FALSE(state.ValidateResize(kWindowed));
    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_NONE);
    const auto restored = sink.Events.back().Ack.value_or(Confirmation{});
    EXPECT_EQ(restored.Token, 42U);
    EXPECT_EQ(restored.Outcome, Outcome::kSucceeded);
    EXPECT_EQ(restored.Actual.Display, Mode::kWindowed);
    EXPECT_EQ(restored.Actual.Content, kWindowed);
    EXPECT_EQ(restored.Actual.Framebuffer, kWindowed);
    EXPECT_TRUE(state.ValidateResize(kWindowed));

    ASSERT_TRUE(state.BeginModeChange(43, Mode::kBorderless, now));
    state.CheckModeTimeout(now + std::chrono::minutes{1});
    const auto timeout = sink.Events.back().Ack.value_or(Confirmation{});
    EXPECT_EQ(timeout.Token, 43U);
    EXPECT_EQ(timeout.Outcome, Outcome::kFailed);
    EXPECT_EQ(timeout.Actual.Display, Mode::kWindowed);
    const auto count = sink.Events.size();
    state.CheckModeTimeout(now + std::chrono::minutes{2});
    EXPECT_EQ(sink.Events.size(), count);
    const auto reverse = state.BeginModeChange(44, Mode::kWindowed, now + std::chrono::minutes{2});
    ASSERT_TRUE(reverse);
    EXPECT_TRUE(*reverse);
    const auto beforeConfigure = sink.Events.size();
    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_ACTIVE);
    EXPECT_EQ(sink.Events.size(), beforeConfigure);
    Configure(state, 1920, 1080, LIBDECOR_WINDOW_STATE_FULLSCREEN);
    EXPECT_FALSE(sink.Events.back().Ack);
    EXPECT_EQ(state.Events.Actual.Display, Mode::kBorderless);
    Configure(state, 0, 0, LIBDECOR_WINDOW_STATE_NONE);
    const auto reversed = sink.Events.back().Ack.value_or(Confirmation{});
    EXPECT_EQ(reversed.Token, 44U);
    EXPECT_EQ(reversed.Outcome, Outcome::kSucceeded);
    EXPECT_EQ(reversed.Actual.Content, kWindowed);
    EXPECT_FALSE(state.ValidateResize(
        {.Width = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()), .Height = kWindowed.Height}));
}

TEST(WaylandMetrics, ModeAckCoalesced)
{
    for (const bool configureBeforeSync : {true, false})
    {
        RecordingSink sink;
        WindowState state;
        state.Events.Sink = &sink;
        Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_NONE);
        const auto now = std::chrono::steady_clock::now();
        const auto retryTime = now + std::chrono::minutes{1};
        ASSERT_EQ(state.BeginModeChange(51, Mode::kBorderless, now), true);
        state.CheckModeTimeout(retryTime);
        EXPECT_EQ(sink.Events.back().Ack.value_or(Confirmation{}).Outcome, Outcome::kFailed);
        ASSERT_EQ(state.BeginModeChange(52, Mode::kWindowed, retryTime), true);
        sink.Events.clear();

        if (configureBeforeSync)
        {
            Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_ACTIVE);
            EXPECT_TRUE(sink.Events.empty());
            state.ModeReversalSynced();
        }
        else
        {
            state.ModeReversalSynced();
            EXPECT_TRUE(sink.Events.empty());
            Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_ACTIVE);
        }
        ASSERT_FALSE(sink.Events.empty());
        const auto confirmed = sink.Events.back().Ack.value_or(Confirmation{});
        EXPECT_EQ(confirmed.Token, 52U);
        EXPECT_EQ(confirmed.Outcome, Outcome::kSucceeded);
        EXPECT_EQ(confirmed.Actual.Display, Mode::kWindowed);
        EXPECT_EQ(state.BeginModeChange(53, Mode::kWindowed, retryTime), false);
        const auto count = sink.Events.size();
        state.CheckModeTimeout(retryTime + std::chrono::minutes{1});
        EXPECT_EQ(sink.Events.size(), count);
    }
}

TEST(WaylandMetrics, ModeAckReversalSyncWithoutConfigure)
{
    RecordingSink sink;
    WindowState state;
    state.Events.Sink = &sink;
    Configure(state, 720, 480, LIBDECOR_WINDOW_STATE_NONE);
    const auto now = std::chrono::steady_clock::now();
    const auto retryTime = now + std::chrono::minutes{1};
    ASSERT_EQ(state.BeginModeChange(61, Mode::kBorderless, now), true);
    state.CheckModeTimeout(retryTime);
    ASSERT_EQ(state.BeginModeChange(62, Mode::kWindowed, retryTime), true);
    sink.Events.clear();
    state.ModeReversalSynced();
    EXPECT_TRUE(sink.Events.empty());
    const auto deadline = retryTime + std::chrono::minutes{1};
    state.CheckModeTimeout(deadline);
    ASSERT_FALSE(sink.Events.empty());
    const auto failed = sink.Events.back().Ack.value_or(Confirmation{});
    EXPECT_EQ(failed.Token, 62U);
    EXPECT_EQ(failed.Outcome, Outcome::kFailed);
    EXPECT_EQ(state.BeginModeChange(63, Mode::kWindowed, deadline), false);
}
} // namespace
} // namespace pg::window::detail
