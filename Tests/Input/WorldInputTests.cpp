#include "../ECS/EcsHostFixture.h"
#include "InputFixture.h"
#include "RequestQueue.h"
#include <EcsError.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <InputAction.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <InputMapping.h>
#include <InputSystem.h>
#include <ScopeAccess.h>
#include <WindowRequests.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <array>
#include <cstddef>
#include <flecs.h>
#include <gtest/gtest.h>
#include <optional>
#include <thread>
#include <utility>
#include <variant>

namespace pg::input::test
{
namespace
{
constexpr double kDelta = 0.01;
constexpr MappingId kGameMapping{.Bytes = {1}};
constexpr Action<bool, Behavior::kState> kOther{"game.other"};

template <class T>
concept HasLegacyKeys = requires(T value) { value.Keys; };

static_assert(!HasLegacyKeys<app::SimulationInput>);

struct WorldInputStep : InputFixture
{
    engine::EngineHost Host;
    module::ScopeBorrow<ecs::World> World;

protected:
    void SetUp() override
    {
        engine::HostOperationReport report;
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, report));
        const auto context = Host.CreateContext(report);
        ASSERT_TRUE(context);
        const auto scope = Host.CreateWorld(*context, report);
        ASSERT_TRUE(scope);
        const auto access = ecs::AcquireWorld(Host, *scope);
        ASSERT_TRUE(access);
        auto borrow = access->TryBorrow();
        ASSERT_TRUE(borrow);
        World = std::move(*borrow);
    }

    void Advance()
    {
        const auto running = app::AdvanceInputSimulation(*World, kDelta, System, Id);
        ASSERT_TRUE(running);
        EXPECT_TRUE(*running);
        EXPECT_FALSE(app::ReadSimulationInput(*World).has_value());
    }
};

TEST_F(WorldInputStep, WorkerRequest)
{
    Open({Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE)});
    Key(PhysicalKey::kE, true);
    app::detail::RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    unsigned visits{};
    unsigned nativeCalls{};
    std::optional<app::WindowRequest> ticket;
    World->Native()
        .system("WorkerRequest")
        .kind(EcsOnUpdate)
        .run(
            [&](auto&)
            {
                const auto view = app::ReadSimulationInput(*World);
                ASSERT_TRUE(view && view->Actions);
                EXPECT_EQ(view->Actions->PressCount(kInteract), visits == 0 ? 1U : 0U);
                if (++visits == 1)
                {
                    std::thread worker(
                        [requests = view->Requests, &ticket]
                        {
                            auto result = requests.Submit(app::SetTitle{"Worker"});
                            ASSERT_TRUE(result);
                            ticket.emplace(std::move(*result));
                        });
                    worker.join();
                }
                else
                {
                    EXPECT_FALSE(view->Requests.Submit(app::ExitGame{}));
                }
            });
    EXPECT_FALSE(app::AdvanceInputSimulation(*World, -1.0, System, Id, endpoint));
    EXPECT_EQ(visits, 0U);
    ASSERT_TRUE(app::AdvanceInputSimulation(*World, kDelta, System, Id, endpoint));
    EXPECT_FALSE(app::ReadSimulationInput(*World));
    if (!ticket)
    {
        FAIL() << "工作线程没有提交请求";
    }
    const auto& submitted = *ticket;
    EXPECT_EQ(submitted.State(), app::RequestState::kPending);
    EXPECT_EQ(nativeCalls, 0U);
    for (const auto& command : queue.TakeReady())
    {
        ASSERT_TRUE(queue.CanExecute(command));
        EXPECT_EQ(command.Id, submitted.Id());
        ++nativeCalls;
        queue.Finish(command.Id, app::RequestState::kSucceeded, {});
    }
    EXPECT_EQ(nativeCalls, 1U);
    EXPECT_EQ(submitted.State(), app::RequestState::kSucceeded);
    Advance();
    EXPECT_EQ(visits, 2U);
}

TEST_F(WorldInputStep, SharedView)
{
    Open({
        Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE),
        Bind(Describe(kOther), DeviceKind::kKeyboard, PhysicalKey::kW),
    });
    Key(PhysicalKey::kE, true);
    Key(PhysicalKey::kW, true);
    Key(PhysicalKey::kE, false);
    Key(PhysicalKey::kE, true);

    int round = 0;
    int reads = 0;
    const auto read = [&]
    {
        ++reads;
        const auto input = app::ReadSimulationInput(*World);
        ASSERT_TRUE(input && input->Actions);
        EXPECT_EQ(input->DeltaSeconds, kDelta);
        const auto step = *input->Actions;
        EXPECT_EQ(step.IsMappingActive(kGameMapping), round == 0);
        EXPECT_EQ(step.PressCount(kInteract), round == 0 ? 2U : 0U);
        EXPECT_EQ(step.Held(kInteract), round == 0);
        EXPECT_EQ(step.Released(kInteract), round == 0);
        EXPECT_EQ(step.Canceled(kInteract), round == 1);
        if (round == 0)
        {
            const auto raw = step.RawEvents();
            ASSERT_EQ(raw.size(), 4U);
            constexpr std::array kKeys{PhysicalKey::kE, PhysicalKey::kW, PhysicalKey::kE, PhysicalKey::kE};
            constexpr std::array kKinds{
                ChangeKind::kPressed,
                ChangeKind::kPressed,
                ChangeKind::kReleased,
                ChangeKind::kPressed,
            };
            ASSERT_EQ(step.Changes().size(), kKeys.size());
            for (std::size_t i = 0; i < kKeys.size(); ++i)
            {
                const auto& event = raw.subspan(i).front();
                const auto* key = std::get_if<KeyEvent>(&event.Payload);
                ASSERT_NE(key, nullptr);
                EXPECT_EQ(key->Physical, kKeys.at(i));
                EXPECT_EQ(key->Down, i != 2);
                EXPECT_EQ(event.Sequence, raw.front().Sequence + i);
                const auto& change = step.Changes().subspan(i).front();
                EXPECT_EQ(change.Kind, kKinds.at(i));
                EXPECT_EQ(change.Key, i == 1 ? kOther.Key : kInteract.Key);
            }
            const auto changes = step.Changes(kInteract);
            ASSERT_EQ(changes.size(), 3U);
            EXPECT_EQ(changes.front().Kind, ChangeKind::kPressed);
            EXPECT_EQ(changes.subspan(1).front().Kind, ChangeKind::kReleased);
            EXPECT_EQ(changes.back().Kind, ChangeKind::kPressed);
        }
        else
        {
            EXPECT_TRUE(step.RawEvents().empty());
            if (round == 1)
            {
                const auto changes = step.Changes();
                ASSERT_EQ(changes.size(), 2U);
                EXPECT_EQ(changes.front().Key, kInteract.Key);
                EXPECT_EQ(changes.back().Key, kOther.Key);
                for (const auto& change : changes)
                {
                    EXPECT_EQ(change.Kind, ChangeKind::kCanceled);
                    EXPECT_EQ(change.Reason, CancelReason::kMappingDeactivated);
                }
            }
            else
            {
                EXPECT_TRUE(step.Changes().empty());
            }
        }
    };
    World->Native()
        .system("FirstReader")
        .kind(EcsOnUpdate)
        .run(
            [&](auto&)
            {
                read();
                if (round == 0)
                {
                    const std::array<MappingRequest, 1> requests{DeactivateMapping{kGameMapping}};
                    ASSERT_TRUE(System.QueueMappings(Id, requests));
                }
                read();
            });
    World->Native()
        .system("SecondReader")
        .kind(EcsPostUpdate)
        .run(
            [&](auto&)
            {
                read();
                read();
            });
    for (; round < 3; ++round)
    {
        Advance();
    }
    EXPECT_EQ(reads, 12);
}

TEST_F(WorldInputStep, RoutedRawEventsAndSuspension)
{
    auto consuming = Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE);
    consuming.Consume = true;
    const std::array mappings{
        MappingContext{.Id = kGameMapping, .Block = true, .Bindings = {consuming}},
        MappingContext{
            .Id = {.Bytes = {2}},
            .Bindings = {Bind(Describe(kOther), DeviceKind::kKeyboard, PhysicalKey::kW)},
        },
    };
    const std::array initial{
        MappingActivation{.Id = kGameMapping, .Priority = 1},
        MappingActivation{.Id = mappings.back().Id, .Priority = 0},
    };
    const auto game = System.CreateContext(mappings, initial);
    const auto editor = System.CreateContext({}, {});
    ASSERT_TRUE(game && editor);
    Id = *game;
    ASSERT_TRUE(System.SetFocus(Id));
    Key(PhysicalKey::kE, true);
    Key(PhysicalKey::kW, true);
    Send(TouchEvent{.Contact = 7, .Phase = TouchPhase::kStart}, 2);
    Send(TouchEvent{.Contact = 7, .Phase = TouchPhase::kCancel}, 2);
    ASSERT_TRUE(System.SetFocus(*editor));
    ASSERT_TRUE(
        System.Submit({.Timestamp = {}, .DeviceId = 3, .WindowId = {}, .Payload = TextCommitEvent{"editor"}}, *editor));

    int reads = 0;
    bool first = true;
    const auto read = [&](auto&)
    {
        ++reads;
        const auto input = app::ReadSimulationInput(*World);
        ASSERT_TRUE(input && input->Actions);
        const auto step = *input->Actions;
        EXPECT_FALSE(step.Held(kInteract));
        EXPECT_FALSE(step.Released(kInteract));
        EXPECT_TRUE(step.Changes(kOther).empty());
        if (first)
        {
            const auto raw = step.RawEvents();
            ASSERT_EQ(raw.size(), 4U);
            for (std::size_t i = 0; i < raw.size(); ++i)
            {
                const auto& event = raw.subspan(i).front();
                EXPECT_EQ(event.Sequence, raw.front().Sequence + i);
                if (i < 2)
                {
                    const auto* key = std::get_if<KeyEvent>(&event.Payload);
                    ASSERT_NE(key, nullptr);
                    EXPECT_TRUE(key->Down);
                    EXPECT_EQ(key->Physical, i == 0 ? PhysicalKey::kE : PhysicalKey::kW);
                }
                else
                {
                    const auto* touch = std::get_if<TouchEvent>(&event.Payload);
                    ASSERT_NE(touch, nullptr);
                    EXPECT_EQ(touch->Contact, 7U);
                    EXPECT_EQ(touch->Phase, i == 2 ? TouchPhase::kStart : TouchPhase::kCancel);
                }
            }
            ASSERT_EQ(step.Changes().size(), 2U);
            EXPECT_EQ(step.Changes().front().Kind, ChangeKind::kPressed);
            EXPECT_EQ(step.Changes().back().Reason, CancelReason::kFocusLost);
        }
        else
        {
            EXPECT_TRUE(step.RawEvents().empty());
            EXPECT_TRUE(step.Changes().empty());
        }
    };
    World->Native().system("FirstReader").kind(EcsOnUpdate).run(read);
    World->Native().system("SecondReader").kind(EcsPostUpdate).run(read);
    Advance();
    first = false;
    Advance();
    ASSERT_TRUE(System.SetFocus(Id));
    Send(TextCommitEvent{"before pause"});
    ASSERT_TRUE(System.SetSuspended(Id, true));
    Send(TextCommitEvent{"during pause"});
    ASSERT_TRUE(System.SetSuspended(Id, false));
    ASSERT_TRUE(System.SetFocus(Id));
    Advance();
    EXPECT_EQ(reads, 6);
}

TEST_F(WorldInputStep, RejectedProgressPreservesPendingInput)
{
    Open({Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE)});
    Key(PhysicalKey::kE, true);
    int visits{};
    bool attemptedNested{};
    World->Native()
        .system("ReadPending")
        .kind(EcsOnUpdate)
        .immediate()
        .run(
            [&](auto&)
            {
                const auto input = app::ReadSimulationInput(*World);
                if (!input)
                {
                    // 直接推进 ECS 时没有 Application 借用，仍应拒绝从即时系统内开启输入步。
                    attemptedNested = true;
                    const auto nested = app::AdvanceInputSimulation(*World, kDelta, System, Id);
                    ASSERT_FALSE(nested);
                    EXPECT_EQ(nested.error(), ecs::MakeEcsError(ecs::EcsError::kUnsafeScenePoint));
                    return;
                }
                ++visits;
                ASSERT_TRUE(input->Actions);
                const auto step = *input->Actions;
                EXPECT_TRUE(step.Held(kInteract));
                EXPECT_EQ(step.PressCount(kInteract), visits == 1 ? 1U : 0U);
                if (visits == 1)
                {
                    ASSERT_EQ(step.Changes().size(), 1U);
                    EXPECT_EQ(step.Changes().front().Kind, ChangeKind::kPressed);
                    ASSERT_EQ(step.RawEvents().size(), 1U);
                    const auto* key = std::get_if<KeyEvent>(&step.RawEvents().front().Payload);
                    ASSERT_NE(key, nullptr);
                    EXPECT_EQ(key->Physical, PhysicalKey::kE);
                    EXPECT_TRUE(key->Down);
                }
                else
                {
                    EXPECT_TRUE(step.Changes().empty());
                    EXPECT_TRUE(step.RawEvents().empty());
                }
            });
    const auto invalid = app::AdvanceInputSimulation(*World, -1.0, System, Id);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidDeltaTime));
    EXPECT_EQ(visits, 0);
    EXPECT_FALSE(app::ReadSimulationInput(*World));
    ASSERT_TRUE(World->Progress(kDelta));
    EXPECT_TRUE(attemptedNested);
    EXPECT_EQ(visits, 0);
    Advance();
    Advance();
    EXPECT_EQ(visits, 2);
}

TEST_F(WorldInputStep, RejectsNestedBorrowAndReleasesAfterFailureOrQuit)
{
    Open({});
    const auto other = System.CreateContext({}, {});
    ASSERT_TRUE(other);
    ASSERT_TRUE(System.SetFocus(*other));
    ASSERT_TRUE(
        System.Submit({.Timestamp = {}, .DeviceId = 3, .WindowId = {}, .Payload = TextCommitEvent{"pending"}}, *other));
    ASSERT_TRUE(System.SetFocus(Id));
    const auto invalid = app::AdvanceInputSimulation(*World, -1.0, System, Id);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidDeltaTime));
    EXPECT_FALSE(app::ReadSimulationInput(*World).has_value());
    ASSERT_TRUE(System.BeginStep(Id));
    EXPECT_FALSE(app::AdvanceInputSimulation(*World, kDelta, System, Id));
    ASSERT_TRUE(System.EndStep(Id));
    bool visited = false;
    World->Native()
        .system("RejectNested")
        .kind(EcsOnUpdate)
        .run(
            [&](auto&)
            {
                visited = true;
                const auto nested = app::AdvanceInputSimulation(*World, kDelta, System, *other);
                ASSERT_FALSE(nested);
                EXPECT_EQ(nested.error(), ecs::MakeEcsError(ecs::EcsError::kUnsafeScenePoint));
                const auto sameContext = app::AdvanceInputSimulation(*World, kDelta, System, Id);
                ASSERT_FALSE(sameContext);
                EXPECT_EQ(sameContext.error(), ecs::MakeEcsError(ecs::EcsError::kUnsafeScenePoint));
                const auto active = app::ReadSimulationInput(*World);
                EXPECT_TRUE(active && active->Actions);
                World->Native().quit();
            });
    const auto result = app::AdvanceInputSimulation(*World, kDelta, System, Id);
    EXPECT_TRUE(visited);
    ASSERT_TRUE(result);
    EXPECT_FALSE(*result);
    EXPECT_FALSE(app::ReadSimulationInput(*World).has_value());
    EXPECT_TRUE(System.DestroyContext(Id));
    const auto pending = System.BeginStep(*other);
    ASSERT_TRUE(pending);
    ASSERT_EQ(pending->RawEvents().size(), 1U);
    const auto* text = std::get_if<TextCommitEvent>(&pending->RawEvents().front().Payload);
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(text->Text, "pending");
    ASSERT_TRUE(System.EndStep(*other));
    EXPECT_TRUE(System.DestroyContext(*other));
}
} // namespace
} // namespace pg::input::test
