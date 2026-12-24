#include "../Input/Fixtures/InputProject/Actions.h"
#include "GameEntryAccess.h"
#include "GameHostFixture.h"
#include "GraphicsApplication.h"
#include "MobileInputSession.h"

#ifdef _WIN32
#include "IOSFrameLoop.h"
#include <IOSWindow.h>
#endif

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
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <string>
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

#ifdef _WIN32
    using Clock = IOSFrameLoop::Clock;
    using IOSPhase = window::ios::Phase;
    static constexpr Clock::time_point kReceived{std::chrono::seconds{1}};
    static constexpr double kMinimumDelta = std::chrono::duration<double>(Clock::duration{1}).count();
    static constexpr auto kRetire = [](std::uint64_t) -> Status { return {}; };
    static constexpr auto kError =
        renderer::MakeRendererError(renderer::RendererStage::kDrain, renderer::RendererError::kNativeFailure);

    static void SubmitTouch(IOSFrameLoop& loop, window::ios::TouchStream& stream, const void* token, IOSPhase phase)
    {
        const auto contact = stream.Accept(token, phase, 12.5F, 32.5F);
        if (!contact)
        {
            FAIL() << "TouchStream did not emit a contact";
        }
        ASSERT_TRUE(loop.Submit(loop.Generation(), *contact, kReceived));
    }

    void CheckIOSDrawableLoss(bool resumed, bool drawable)
    {
        IOSFrameLoop loop(Input());
        ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
        const auto previous = loop.Generation();
        ASSERT_TRUE(loop.Submit(previous, {.Id = 1, .Kind = IOSPhase::kStart}, kReceived));
        Observation delivered;
        Step(delivered);
        ASSERT_TRUE(delivered.Held);

        std::vector<std::uint64_t> retired;
        const auto retire = [&](std::uint64_t generation) -> Status
        {
            EXPECT_EQ(loop.Generation(), 0U);
            retired.push_back(generation);
            return {};
        };
        ASSERT_TRUE(loop.SetState(resumed, drawable, true, retire));
        std::vector<std::string> callsWhileInvalid;
        const auto advance = [&](double) -> Result<bool>
        {
            callsWhileInvalid.emplace_back("advance");
            return true;
        };
        const auto draw = [&](std::uint64_t) -> Result<LoopControl>
        {
            callsWhileInvalid.emplace_back("draw");
            return LoopControl::kContinue;
        };
        EXPECT_EQ(loop.Tick(0, kReceived, advance, draw), LoopControl::kContinue);
        EXPECT_EQ(loop.Tick(previous, kReceived, advance, draw), LoopControl::kContinue);
        ASSERT_TRUE(loop.SetState(true, true, true, retire));
        EXPECT_GT(loop.Generation(), previous);
        EXPECT_EQ(loop.Tick(previous, kReceived, advance, draw), LoopControl::kContinue);
        EXPECT_TRUE(callsWhileInvalid.empty());
        EXPECT_EQ(retired, (std::vector{previous}));
        Observation afterZero;
        Step(afterZero);
        EXPECT_EQ(afterZero.Cancels, (std::vector{input::CancelReason::kSessionSuspended}));
    }
#endif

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

#ifdef _WIN32
TEST_F(MobileSession, IOSPrimaryGroup)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    window::ios::TouchStream stream;
    const char firstFinger{};
    const char secondFinger{};
    const char thirdFinger{};
    SubmitTouch(loop, stream, &firstFinger, IOSPhase::kStart);
    SubmitTouch(loop, stream, &secondFinger, IOSPhase::kStart);
    SubmitTouch(loop, stream, &firstFinger, IOSPhase::kEnd);
    SubmitTouch(loop, stream, &thirdFinger, IOSPhase::kStart);

    Observation group;
    Step(group);
    EXPECT_EQ(group.Presses, 1U);
    ASSERT_EQ(group.Raw.size(), 4U);
    EXPECT_FALSE(group.Held);
    const auto& first = group.Raw.front();
    EXPECT_EQ(first.Timestamp, kReceived);
    EXPECT_EQ(first.DeviceId, 1U);
    EXPECT_EQ(first.WindowId, 1U);
    const auto& touch = std::get<input::TouchEvent>(first.Payload);
    EXPECT_EQ(touch.Contact, 1U);
    EXPECT_EQ(touch.Phase, TouchPhase::kStart);
    EXPECT_FLOAT_EQ(touch.Position.X, 12.5F);
    EXPECT_FLOAT_EQ(touch.Position.Y, 32.5F);

    SubmitTouch(loop, stream, &secondFinger, IOSPhase::kEnd);
    SubmitTouch(loop, stream, &thirdFinger, IOSPhase::kEnd);
    SubmitTouch(loop, stream, &firstFinger, IOSPhase::kStart);
    SubmitTouch(loop, stream, &firstFinger, IOSPhase::kEnd);
    SubmitTouch(loop, stream, &secondFinger, IOSPhase::kStart);
    SubmitTouch(loop, stream, &secondFinger, IOSPhase::kEnd);
    Observation next;
    Step(next);
    EXPECT_EQ(next.Presses, 2U);
    EXPECT_EQ(next.Raw.size(), 6U);
}

TEST_F(MobileSession, IOSSystemCancel)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    window::ios::TouchStream stream;
    const char token{};
    SubmitTouch(loop, stream, &token, IOSPhase::kStart);
    SubmitTouch(loop, stream, &token, IOSPhase::kCancel);
    Observation unseen;
    Step(unseen);
    EXPECT_EQ(unseen.Presses, 0U);
    EXPECT_EQ(unseen.Raw.size(), 2U);
    EXPECT_TRUE(unseen.Cancels.empty());

    SubmitTouch(loop, stream, &token, IOSPhase::kStart);
    const char secondary{};
    SubmitTouch(loop, stream, &secondary, IOSPhase::kStart);
    Observation started;
    Step(started);
    ASSERT_TRUE(started.Held);
    ASSERT_EQ(started.Raw.size(), 2U);
    const auto secondaryId = std::get<input::TouchEvent>(started.Raw.back().Payload).Contact;
    SubmitTouch(loop, stream, &token, IOSPhase::kCancel);
    Observation delivered;
    Step(delivered);
    EXPECT_EQ(delivered.Cancels, (std::vector{input::CancelReason::kSystemCanceled}));
    EXPECT_FALSE(delivered.Held);
    SubmitTouch(loop, stream, &secondary, IOSPhase::kEnd);
    Observation following;
    Step(following);
    EXPECT_TRUE(following.Cancels.empty());
    EXPECT_EQ(following.Presses, 0U);
    ASSERT_EQ(following.Raw.size(), 1U);
    const auto& ended = std::get<input::TouchEvent>(following.Raw.front().Payload);
    EXPECT_EQ(ended.Contact, secondaryId);
    EXPECT_EQ(ended.Phase, TouchPhase::kEnd);

    SubmitTouch(loop, stream, &token, IOSPhase::kStart);
    Observation next;
    Step(next);
    EXPECT_EQ(next.Presses, 1U);
    EXPECT_TRUE(next.Held);
}

TEST_F(MobileSession, IOSStaleTickPreservesClockReset)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    const auto previous = loop.Generation();
    ASSERT_FALSE(Input().TakeClockReset());
    ASSERT_TRUE(loop.SetState(false, true, false, kRetire));
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    ASSERT_NE(loop.Generation(), previous);

    const auto advance = [](double) -> Result<bool>
    {
        ADD_FAILURE() << "Stale tick advanced simulation";
        return true;
    };
    const auto draw = [](std::uint64_t) -> Result<LoopControl>
    {
        ADD_FAILURE() << "Stale tick drew a frame";
        return LoopControl::kContinue;
    };
    EXPECT_EQ(loop.Tick(previous, kReceived, advance, draw), LoopControl::kContinue);
    EXPECT_TRUE(Input().TakeClockReset());
    EXPECT_FALSE(Input().TakeClockReset());
}

TEST_F(MobileSession, IOSResumeSameLayer)
{
    IOSFrameLoop loop(Input());
    std::vector<std::uint64_t> retired;
    const auto retire = [&](std::uint64_t generation) -> Status
    {
        retired.push_back(generation);
        return {};
    };
    const auto context = Input().Game().Context();
    ASSERT_TRUE(loop.SetState(true, true, true, retire));
    const auto previous = loop.Generation();
    ASSERT_NE(previous, 0U);
    const window::ios::Contact start{.Id = 1, .Kind = IOSPhase::kStart};
    ASSERT_TRUE(loop.Submit(previous, start, kReceived));
    const auto frame = [](std::uint64_t) -> Result<LoopControl> { return LoopControl::kContinue; };
    Observation delivered;
    const auto first = [&](double) -> Result<bool>
    {
        Step(delivered);
        return true;
    };
    EXPECT_EQ(loop.Tick(previous, kReceived, first, frame), LoopControl::kContinue);
    ASSERT_TRUE(delivered.Held);
    ASSERT_TRUE(loop.SetState(true, true, false, retire));
    ASSERT_TRUE(loop.SetState(false, true, false, retire));
    ASSERT_TRUE(loop.SetState(false, true, false, retire));
    ASSERT_TRUE(loop.SetState(true, true, true, retire));

    const auto current = loop.Generation();
    EXPECT_GT(current, previous);
    EXPECT_EQ(retired, (std::vector{previous}));
    EXPECT_EQ(Input().Game().Context(), context);
    std::vector<std::string> calls;
    Observation resumed;
    double delta{};
    const auto advance = [&](double seconds) -> Result<bool>
    {
        calls.emplace_back("advance");
        delta = seconds;
        Step(resumed);
        return true;
    };
    const auto draw = [&](std::uint64_t generation) -> Result<LoopControl>
    {
        calls.emplace_back("draw");
        EXPECT_EQ(generation, current);
        return LoopControl::kContinue;
    };
    const auto now = kReceived + std::chrono::seconds{10};
    EXPECT_EQ(loop.Tick(previous, now, advance, draw), LoopControl::kContinue);
    EXPECT_TRUE(calls.empty());
    ASSERT_TRUE(loop.Submit(previous, start, now));
    EXPECT_EQ(loop.Tick(current, now, advance, draw), LoopControl::kContinue);
    EXPECT_EQ(resumed.Cancels, (std::vector{input::CancelReason::kFocusLost}));
    EXPECT_TRUE(resumed.Raw.empty());
    EXPECT_EQ(calls, (std::vector<std::string>{"advance", "draw"}));
    EXPECT_DOUBLE_EQ(delta, kMinimumDelta);
}

TEST_F(MobileSession, IOSPause) { CheckIOSDrawableLoss(false, true); }

TEST_F(MobileSession, IOSZeroSize) { CheckIOSDrawableLoss(true, false); }

TEST_F(MobileSession, IOSFocusOnly)
{
    IOSFrameLoop loop(Input());
    std::vector<std::uint64_t> retired;
    const auto retire = [&](std::uint64_t generation) -> Status
    {
        retired.push_back(generation);
        return {};
    };
    ASSERT_TRUE(loop.SetState(true, true, true, retire));
    const auto current = loop.Generation();
    ASSERT_TRUE(loop.SetState(true, true, false, retire));
    EXPECT_EQ(loop.Generation(), current);
    EXPECT_FALSE(loop.ReceivesInput());
    ASSERT_TRUE(loop.Submit(current, {.Id = 1, .Kind = IOSPhase::kStart}, kReceived));
    unsigned draws{};
    Observation unfocused;
    const auto advance = [&](double) -> Result<bool>
    {
        Step(unfocused);
        return true;
    };
    const auto draw = [&](std::uint64_t) -> Result<LoopControl>
    {
        ++draws;
        return LoopControl::kContinue;
    };
    EXPECT_EQ(loop.Tick(current, kReceived, advance, draw), LoopControl::kContinue);
    EXPECT_TRUE(unfocused.Raw.empty());
    EXPECT_EQ(draws, 1U);
    EXPECT_TRUE(retired.empty());
}

TEST_F(MobileSession, IOSStopBeforeDraw)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    unsigned draws{};
    const auto stopped = loop.Tick(
        loop.Generation(), kReceived, [](double) -> Result<bool> { return false; },
        [&](std::uint64_t) -> Result<LoopControl>
        {
            ++draws;
            return LoopControl::kContinue;
        });
    EXPECT_EQ(stopped, LoopControl::kStop);
    EXPECT_EQ(draws, 0U);
}

TEST_F(MobileSession, IOSAdvanceError)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    unsigned draws{};
    const auto failed = loop.Tick(
        loop.Generation(), kReceived, [](double) -> Result<bool> { return std::unexpected(kError); },
        [&](std::uint64_t) -> Result<LoopControl>
        {
            ++draws;
            return LoopControl::kContinue;
        });
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error(), kError);
    EXPECT_EQ(draws, 0U);
}

TEST_F(MobileSession, IOSAdvanceRetiresCurrentDrawable)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    const auto generation = loop.Generation();
    const auto advance = [&](double) -> Result<bool>
    {
        EXPECT_TRUE(loop.SetState(true, false, true, kRetire));
        EXPECT_TRUE(loop.SetState(true, true, true, kRetire));
        return true;
    };
    unsigned draws{};
    const auto draw = [&](std::uint64_t) -> Result<LoopControl>
    {
        ++draws;
        return LoopControl::kContinue;
    };
    EXPECT_EQ(loop.Tick(generation, kReceived, advance, draw), LoopControl::kContinue);
    EXPECT_GT(loop.Generation(), generation);
    EXPECT_EQ(draws, 0U);
}

TEST_F(MobileSession, IOSAdvancesWorldOnce)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    const auto generation = loop.Generation();
    ASSERT_TRUE(loop.Submit(generation, {.Id = 1, .Kind = IOSPhase::kStart}, kReceived));
    unsigned draws{};
    const scene::SceneRecipe recipe{};
    const auto run = RunWithEntry(
        Host(), game_fixture::kOwner, "fixture", "scene", &recipe,
        [&](GameEntry& entry) -> Status
        {
            const auto advance = [&](double delta) { return Input().Advance(entry, delta); };
            const auto draw = [&](std::uint64_t) -> Result<LoopControl>
            {
                ++draws;
                return LoopControl::kContinue;
            };
            EXPECT_EQ(loop.Tick(generation, kReceived, advance, draw), LoopControl::kContinue);
            EXPECT_EQ(loop.Tick(generation, kReceived + Clock::duration{1}, advance, draw), LoopControl::kStop);
            Input().BeginStop();
            return {};
        });
    ASSERT_TRUE(run);
    EXPECT_EQ(game_fixture::Observed().Count, 1U);
    EXPECT_EQ(game_fixture::Observed().ProgressCalls, 2U);
    EXPECT_EQ(draws, 1U);
}

TEST_F(MobileSession, IOSDrawFailure)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    const auto generation = loop.Generation();
    double delta{};
    const auto advance = [&](double seconds) -> Result<bool>
    {
        delta = seconds;
        return true;
    };
    const auto retry =
        loop.Tick(generation, kReceived, advance,
                  [](std::uint64_t) -> Result<LoopControl>
                  {
                      return std::unexpected(renderer::MakeRendererError(
                          renderer::RendererStage::kDrain, renderer::RendererError::kSurfaceRetirementPending));
                  });
    EXPECT_EQ(retry, LoopControl::kContinue);
    const auto stop = loop.Tick(generation, kReceived + std::chrono::seconds{5}, advance,
                                [](std::uint64_t) -> Result<LoopControl> { return LoopControl::kStop; });
    EXPECT_EQ(stop, LoopControl::kStop);
    EXPECT_DOUBLE_EQ(delta, kMinimumDelta);
}

TEST_F(MobileSession, IOSDrawFatalError)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    const auto failure = loop.Tick(
        loop.Generation(), kReceived, [](double) -> Result<bool> { return true; },
        [](std::uint64_t) -> Result<LoopControl> { return std::unexpected(kError); });
    ASSERT_FALSE(failure);
    EXPECT_EQ(failure.error(), kError);
}

TEST_F(MobileSession, IOSRetireFailure)
{
    IOSFrameLoop loop(Input());
    ASSERT_TRUE(loop.SetState(true, true, true, kRetire));
    const auto previous = loop.Generation();
    unsigned retires{};
    const auto retire = [&](std::uint64_t generation) -> Status
    {
        EXPECT_EQ(generation, previous);
        EXPECT_EQ(loop.Generation(), 0U);
        ++retires;
        return std::unexpected(kError);
    };
    const auto status = loop.SetState(false, true, false, retire);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error(), kError);
    EXPECT_EQ(loop.Generation(), 0U);
    EXPECT_FALSE(loop.ReceivesInput());
    EXPECT_TRUE(loop.SetState(false, true, false, retire));
    EXPECT_EQ(retires, 1U);
}
#endif
} // namespace
} // namespace pg::app::detail
