#include "../Input/Fixtures/InputProject/Actions.h"
#include "GameEntryAccess.h"
#include "GameHostFixture.h"
#include "GraphicsApplication.h"
#include "MobileInputSession.h"

#include <AndroidWindow.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <InputAction.h>
#include <InputAssets.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <InputMapping.h>
#include <InputSystem.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <WindowRequests.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace pg::app::detail
{
namespace
{
using input::TouchPhase;
using input_project::kInteract;

class MobileSession : public testing::Test
{
protected:
    void SetUp() override
    {
        Fixture.Start();
        constexpr input::MappingId kMapping{.Bytes = {1}};
        input::Binding touch{};
        touch.Action = Describe(kInteract);
        touch.Device = input::DeviceKind::kTouch;
        touch.Control = input::TouchControl::kPrimary;
        const input::MappingBundle bundle{
            .Mappings = {{.Id = kMapping, .Bindings = {touch}}},
            .InitialMappings = {{.Id = kMapping}},
        };
        ASSERT_TRUE(Input().Start(Host(), bundle));
        ASSERT_TRUE(Input().SetState(true, true, true));
        EXPECT_TRUE(Input().TakeClockReset());
    }

    void TearDown() override
    {
        Input().FinishStop();
        Fixture.Shutdown();
    }

    void Touch(TouchPhase phase, std::uint64_t contact = 1)
    {
        ASSERT_TRUE(Input().Submit({.Timestamp = {},
                                    .DeviceId = 1,
                                    .WindowId = 1,
                                    .Payload = input::TouchEvent{.Contact = contact, .Phase = phase}}));
    }

    struct Observation
    {
        unsigned Presses{};
        bool Held{};
        bool Released{};
        std::size_t Changes{};
        std::vector<input::CancelReason> Cancels;
        std::vector<input::Event> Raw;
    };

    void Step(Observation& observation)
    {
        const auto id = Input().Game().Context();
        const auto step = Input().System().BeginStep(id);
        ASSERT_TRUE(step);
        observation.Presses = step->PressCount(kInteract);
        observation.Held = step->Held(kInteract);
        observation.Released = step->Released(kInteract);
        observation.Changes = step->Changes().size();
        for (const auto& change : step->Changes())
        {
            if (change.Reason)
            {
                observation.Cancels.push_back(*change.Reason);
            }
        }
        observation.Raw.assign(step->RawEvents().begin(), step->RawEvents().end());
        ASSERT_TRUE(Input().System().EndStep(id));
    }

    [[nodiscard]] engine::EngineHost& Host() noexcept { return Fixture.Host; }
    [[nodiscard]] MobileInputSession& Input() noexcept { return Session; }

private:
    game_fixture::HostFixture Fixture;
    MobileInputSession Session;
};

TEST_F(MobileSession, PauseResumeInOnePoll)
{
    const auto before = Input().Game().Context();
    Touch(TouchPhase::kStart);
    Observation delivered;
    Step(delivered);
    EXPECT_TRUE(delivered.Held);
    ASSERT_TRUE(Input().SetState(true, true, false));
    ASSERT_TRUE(Input().SetState(false, true, false));
    ASSERT_TRUE(Input().SetState(false, true, false));
    ASSERT_TRUE(Input().SetState(true, true, true));
    Touch(TouchPhase::kStart, 2);

    Observation resumed;
    Step(resumed);
    EXPECT_EQ(resumed.Cancels, (std::vector{input::CancelReason::kFocusLost}));
    EXPECT_EQ(resumed.Presses, 1U);
    EXPECT_TRUE(Input().TakeClockReset());
    EXPECT_FALSE(Input().TakeClockReset());
    EXPECT_EQ(Input().Game().Context(), before);
}

TEST_F(MobileSession, SuspendDropsUnseenTouch)
{
    Touch(TouchPhase::kStart);
    ASSERT_TRUE(Input().SetState(false, true, true));
    ASSERT_TRUE(Input().SetState(true, true, true));
    Touch(TouchPhase::kMove);
    Touch(TouchPhase::kEnd);

    Observation resumed;
    Step(resumed);
    EXPECT_EQ(resumed.Presses, 0U);
    EXPECT_TRUE(resumed.Raw.empty());
}

using MobileSurface = MobileSession;

TEST_F(MobileSurface, StaleTouch)
{
    using namespace window::android;
    TouchStream stream;
    std::vector<Contact> contacts;
    constexpr std::array kPoints{Point{.Id = 1, .X = 30.F, .Y = 40.F}};
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Points = kPoints}, 1.F, contacts));
    ASSERT_EQ(contacts.size(), 1U);
    Touch(TouchPhase::kStart);

    ASSERT_TRUE(Input().SetState(true, false, true));
    stream.Reset();
    contacts.clear();
    ASSERT_TRUE(Input().SetState(true, true, true));

    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kMove, .Points = kPoints}, 1.F, contacts));
    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kUp, .Points = kPoints}, 1.F, contacts));
    EXPECT_TRUE(contacts.empty());
    Observation stale;
    Step(stale);
    EXPECT_EQ(stale.Presses, 0U);

    ASSERT_TRUE(stream.Accept({.Device = 1, .Kind = Action::kDown, .Points = kPoints}, 1.F, contacts));
    ASSERT_EQ(contacts.size(), 1U);
    EXPECT_EQ(contacts.front().Kind, Phase::kStart);
    Touch(TouchPhase::kStart);
    Observation resumed;
    Step(resumed);
    EXPECT_EQ(resumed.Presses, 1U);
}

TEST_F(MobileSession, SuspendEndsOnlyDeliveredState)
{
    Touch(TouchPhase::kStart);
    Observation delivered;
    Step(delivered);
    EXPECT_TRUE(delivered.Held);
    ASSERT_TRUE(Input().SetState(false, true, false));
    ASSERT_TRUE(Input().SetState(true, true, true));

    Observation resumed;
    Step(resumed);
    EXPECT_EQ(resumed.Cancels, (std::vector{input::CancelReason::kSessionSuspended}));
    Observation next;
    Step(next);
    EXPECT_EQ(next.Changes, 0U);
}

TEST_F(MobileSession, ReleaseBeforePause)
{
    Touch(TouchPhase::kStart);
    Observation delivered;
    Step(delivered);
    EXPECT_TRUE(delivered.Held);
    Touch(TouchPhase::kEnd);
    ASSERT_TRUE(Input().SetState(false, true, false));
    ASSERT_TRUE(Input().SetState(true, true, true));

    Observation resumed;
    Step(resumed);
    EXPECT_TRUE(resumed.Released);
    EXPECT_TRUE(resumed.Cancels.empty());
}

TEST_F(MobileSession, FocusLossStartsFreshGesture)
{
    Touch(TouchPhase::kStart);
    Observation delivered;
    Step(delivered);
    EXPECT_TRUE(delivered.Held);
    ASSERT_TRUE(Input().SetState(true, true, false));
    Touch(TouchPhase::kStart, 2);
    ASSERT_TRUE(Input().SetState(true, true, true));
    Touch(TouchPhase::kMove);
    Touch(TouchPhase::kStart);

    Observation refocused;
    Step(refocused);
    EXPECT_EQ(refocused.Cancels, (std::vector{input::CancelReason::kFocusLost}));
    EXPECT_EQ(refocused.Presses, 1U);
    EXPECT_EQ(refocused.Raw.size(), 1U);
    EXPECT_FALSE(Input().TakeClockReset());
}

TEST_F(MobileSession, ExitAndUnsupportedRequests)
{
    const auto endpoint = Input().Game().Requests();
    const auto title = endpoint.Submit(SetTitle{.Title = "Android"});
    const auto exit = endpoint.Submit(ExitGame{});
    const auto pending = endpoint.Submit(ExitGame{});
    ASSERT_TRUE(title && exit && pending);
    EXPECT_EQ(title->State(), RequestState::kUnsupported);
    EXPECT_EQ(exit->State(), RequestState::kPending);
    {
        const auto entry = BorrowGameEntry(Host(), game_fixture::kOwner);
        ASSERT_TRUE(entry);
        const auto running = Input().Advance(**entry, 0.01);
        ASSERT_TRUE(running);
        EXPECT_FALSE(*running);
    }
    EXPECT_EQ(exit->State(), RequestState::kSucceeded);
    Input().BeginStop();
    Input().BeginStop();
    EXPECT_EQ(pending->State(), RequestState::kCanceled);
}

TEST_F(MobileSession, AdvancesWorldWithTouchAndGameRequests)
{
    const scene::SceneRecipe recipe{};
    Touch(TouchPhase::kStart);
    const auto run = RunWithEntry(Host(), game_fixture::kOwner, "fixture", "scene", &recipe,
                                  [&](GameEntry& entry) -> Status
                                  {
                                      EXPECT_EQ(Input().Advance(entry, 0.01), true);
                                      EXPECT_EQ(Input().Advance(entry, 0.01), false);
                                      Input().BeginStop();
                                      return {};
                                  });
    ASSERT_TRUE(run);
    EXPECT_EQ(game_fixture::Observed().Count, 1U);
    EXPECT_EQ(game_fixture::Observed().ProgressCalls, 2U);
}
} // namespace
} // namespace pg::app::detail
