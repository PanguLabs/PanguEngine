#include "WindowControl.h"

#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <gtest/gtest.h>
#include <vector>

namespace pg::window
{
namespace
{
class RecordingSink final : public EventSink
{
public:
    Status OnWindow(const WindowEvent& event) override
    {
        if (event.Ack)
        {
            Confirmations.push_back(*event.Ack);
        }
        if (event.Kind == EventKind::kCloseRequested)
        {
            CloseRequests.push_back(event);
        }
        return {};
    }

    std::vector<Confirmation> Confirmations;
    std::vector<WindowEvent> CloseRequests;
};

TEST(MacControl, ReverseWhilePending)
{
    RecordingSink sink;
    detail::WindowControl state;
    state.Actual.Id = 7;
    state.Sink = &sink;

    EXPECT_TRUE(state.BeginModeChange(41, Mode::kBorderless));
    EXPECT_EQ(state.Actual.Display, Mode::kWindowed);
    EXPECT_TRUE(sink.Confirmations.empty());

    EXPECT_FALSE(state.BeginModeChange(42, Mode::kWindowed));
    ASSERT_EQ(sink.Confirmations.size(), 1U);
    EXPECT_EQ(sink.Confirmations.back().Token, 42U);
    EXPECT_EQ(sink.Confirmations.back().Outcome, Outcome::kFailed);
    EXPECT_EQ(sink.Confirmations.back().Actual.Display, Mode::kWindowed);
    EXPECT_EQ(sink.Confirmations.back().Actual.Id, 7U);

    state.FinishModeChange(Mode::kBorderless, Mode::kBorderless, {});
    ASSERT_EQ(sink.Confirmations.size(), 2U);
    EXPECT_EQ(sink.Confirmations.back().Token, 41U);
    EXPECT_EQ(sink.Confirmations.back().Outcome, Outcome::kSucceeded);
    EXPECT_EQ(sink.Confirmations.back().Actual.Display, Mode::kBorderless);
    EXPECT_EQ(state.Actual.Display, Mode::kBorderless);

    EXPECT_TRUE(state.BeginModeChange(43, Mode::kWindowed));
    state.FinishModeChange(Mode::kBorderless, Mode::kBorderless, {});
    EXPECT_EQ(sink.Confirmations.size(), 2U);
    EXPECT_EQ(state.Actual.Display, Mode::kBorderless);
    state.FinishModeChange(Mode::kWindowed, Mode::kWindowed, {});
    ASSERT_EQ(sink.Confirmations.size(), 3U);
    EXPECT_EQ(sink.Confirmations.back().Token, 43U);
    EXPECT_EQ(sink.Confirmations.back().Outcome, Outcome::kSucceeded);
    EXPECT_EQ(sink.Confirmations.back().Actual.Display, Mode::kWindowed);

    state.FinishModeChange(Mode::kBorderless, Mode::kBorderless, {});
    EXPECT_EQ(sink.Confirmations.size(), 3U);
    EXPECT_EQ(state.Actual.Display, Mode::kWindowed);
}

TEST(MacControl, CloseTwice)
{
    RecordingSink sink;
    detail::WindowControl state;
    state.Actual.Id = 9;
    state.Sink = &sink;

    state.RequestClose();
    ASSERT_EQ(sink.CloseRequests.size(), 1U);
    EXPECT_EQ(sink.CloseRequests.back().NativeGeneration, 9U);
    EXPECT_FALSE(sink.CloseRequests.back().Ack);

    state.InModalDialog = true;
    state.RequestClose();
    state.RequestClose();
    EXPECT_EQ(sink.CloseRequests.size(), 1U);
    EXPECT_EQ(state.Actual.Id, 9U);
    EXPECT_TRUE(sink.Confirmations.empty());

    state.InModalDialog = false;
    state.RequestClose();
    ASSERT_EQ(sink.CloseRequests.size(), 2U);
    EXPECT_EQ(sink.CloseRequests.back().Actual.Id, 9U);
}

TEST(MacControl, InitialFullscreenFailurePreservesWindow)
{
    RecordingSink sink;
    detail::WindowControl state;
    state.Actual.Id = 11;
    state.Sink = &sink;

    state.BeginInitialFullscreen();
    state.FinishModeChange(Mode::kBorderless, Mode::kWindowed, detail::Fail(detail::Failure::kUnsupported),
                           Outcome::kUnsupported);
    EXPECT_TRUE(state.TakeResult());
    EXPECT_EQ(state.Actual.Id, 11U);
    EXPECT_EQ(state.Actual.Display, Mode::kWindowed);
    EXPECT_FALSE(state.PendingMode);

    state.BeginInitialFullscreen();
    state.FinishModeChange(Mode::kBorderless, Mode::kWindowed, detail::Fail(detail::Failure::kNative));
    EXPECT_TRUE(state.TakeResult());
    EXPECT_EQ(state.Actual.Id, 11U);
    EXPECT_EQ(state.Actual.Display, Mode::kWindowed);
    EXPECT_FALSE(state.PendingMode);
    EXPECT_TRUE(sink.Confirmations.empty());

    EXPECT_TRUE(state.BeginModeChange(0, Mode::kBorderless));
    state.FinishModeChange(Mode::kBorderless, Mode::kWindowed, detail::Fail(detail::Failure::kNative));
    EXPECT_EQ(state.TakeResult(), detail::Fail(detail::Failure::kNative));
}
} // namespace
} // namespace pg::window
