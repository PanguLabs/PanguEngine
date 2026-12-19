#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputFixture.h"
#include "InputMapping.h"
#include "InputSystem.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <gtest/gtest.h>
#include <variant>

namespace pg::input::test
{
namespace
{
constexpr MappingId kGameplay{.Bytes = {1}};
constexpr MappingId kMenu{.Bytes = {2}};
constexpr MappingId kCamera{.Bytes = {3}};
constexpr MappingId kOverlay{.Bytes = {4}};
constexpr MappingId kBlock{.Bytes = {5}};
constexpr MappingId kMissing{.Bytes = {99}};
constexpr Action<float, Behavior::kState> kPitch{"game.pitch"};
constexpr Action<float, Behavior::kState> kScroll{"ui.scroll"};
constexpr Action<float, Behavior::kState> kPan{"ui.pan"};
constexpr Action<float, Behavior::kState> kThrottle{"game.throttle"};

Binding TriggerButton()
{
    auto binding = Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadTrigger::kRightTrigger);
    binding.Convert = Conversion::kAxisToDigital;
    binding.DeadZone = 0.F;
    binding.Press = 0.6F;
    binding.Release = 0.4F;
    return binding;
}

Binding RightAxis(Action<float, Behavior::kState> action, Component component, bool consume = false)
{
    auto binding = Bind(Describe(action), DeviceKind::kGamepad, GamepadStick::kRightStick);
    binding.InputComponent = component;
    binding.Consume = consume;
    return binding;
}

struct InputLayers : InputFixture
{
    void Trigger(float value) { Send(GamepadTriggerEvent{.Trigger = GamepadTrigger::kRightTrigger, .Value = value}); }
    void Stick(GamepadStick stick, Axis2 value) { Send(GamepadStickEvent{.Stick = stick, .Value = value}); }
};

TEST_F(InputLayers, AtomicSwitch)
{
    auto gameplayYaw = RightAxis(kYaw, Component::kX, true);
    auto menuPan = RightAxis(kPan, Component::kX, true);
    const std::array mappings{
        MappingContext{
            .Id = kGameplay,
            .Bindings = {KeyAxis(PhysicalKey::kW, Component::kY, 1.F), TriggerButton(), gameplayYaw},
        },
        MappingContext{.Id = kMenu, .Bindings = {menuPan}},
        MappingContext{.Id = kBlock, .Block = true, .Bindings = {}},
    };
    const std::array initial{
        MappingActivation{.Id = kGameplay, .Priority = 0},
        MappingActivation{.Id = kMenu, .Priority = 0},
    };
    const auto game = System.CreateContext(mappings, initial);
    const auto other = System.CreateContext(mappings, initial);
    ASSERT_TRUE(game && other);
    Id = *game;
    ASSERT_TRUE(System.SetFocus(Id));
    Key(PhysicalKey::kW, true);
    Trigger(0.6F);
    Trigger(0.5F);
    Stick(GamepadStick::kRightStick, {.X = 1.F});
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    const std::array<MappingRequest, 2> invalidBatch{
        DeactivateMapping{kGameplay},
        ActivateMapping{.Id = kMissing, .Priority = 42},
    };
    EXPECT_FALSE(System.QueueMappings(Id, invalidBatch));
    const std::array<MappingRequest, 1> inactive{SetMappingPriority{.Id = kBlock, .Priority = 1}};
    EXPECT_FALSE(System.QueueMappings(Id, inactive));
    const std::array<MappingRequest, 4> noChange{
        ActivateMapping{.Id = kGameplay, .Priority = 0},
        SetMappingPriority{.Id = kGameplay, .Priority = 2},
        SetMappingPriority{.Id = kGameplay, .Priority = 0},
        DeactivateMapping{kBlock},
    };
    ASSERT_TRUE(System.QueueMappings(Id, noChange));
    ASSERT_TRUE(System.EndStep(Id));
    Trigger(0.5F);
    Stick(GamepadStick::kRightStick, {.X = 1.F});
    const auto intact = System.BeginStep(Id);
    ASSERT_TRUE(intact);
    EXPECT_TRUE(intact->IsMappingActive(kGameplay));
    EXPECT_TRUE(intact->Held(kMove));
    EXPECT_TRUE(intact->Held(kInteract));
    EXPECT_TRUE(intact->Held(kPan));
    EXPECT_FALSE(intact->Held(kYaw));
    EXPECT_TRUE(intact->Changes().empty());
    const std::array<MappingRequest, 2> transient{
        ActivateMapping{.Id = kBlock, .Priority = 1},
        DeactivateMapping{kBlock},
    };
    ASSERT_TRUE(System.QueueMappings(Id, transient));
    ASSERT_TRUE(System.EndStep(Id));
    const auto before = System.BeginStep(Id);
    ASSERT_TRUE(before);
    EXPECT_TRUE(before->Changes().empty());
    std::array<MappingRequest, 2> switchBatch{
        DeactivateMapping{kGameplay},
        ActivateMapping{.Id = kBlock, .Priority = 2},
    };
    ASSERT_TRUE(System.QueueMappings(Id, switchBatch));
    switchBatch.front() = ActivateMapping{.Id = kGameplay, .Priority = 0};
    const std::array<MappingRequest, 1> queuedPriority{SetMappingPriority{.Id = kBlock, .Priority = 3}};
    ASSERT_TRUE(System.QueueMappings(Id, queuedPriority));
    EXPECT_FALSE(System.QueueMappings(Id, invalidBatch));
    EXPECT_TRUE(before->IsMappingActive(kGameplay));
    EXPECT_FALSE(before->IsMappingActive(kBlock));
    ASSERT_TRUE(System.EndStep(Id));
    const auto after = System.BeginStep(Id);
    ASSERT_TRUE(after);
    EXPECT_FALSE(after->IsMappingActive(kGameplay));
    EXPECT_TRUE(after->IsMappingActive(kBlock));
    const auto changes = after->Changes();
    ASSERT_EQ(changes.size(), 3U);
    EXPECT_EQ(changes.front().Key, kInteract.Key);
    EXPECT_EQ(changes.subspan(1).front().Key, kMove.Key);
    EXPECT_EQ(changes.back().Key, kPan.Key);
    EXPECT_EQ(changes.front().Reason, CancelReason::kMappingDeactivated);
    EXPECT_EQ(changes.subspan(1).front().Reason, CancelReason::kMappingDeactivated);
    EXPECT_EQ(changes.back().Reason, CancelReason::kMappingBlocked);
    EXPECT_TRUE(after->RawEvents().empty());
    const auto isolated = System.BeginStep(*other);
    ASSERT_TRUE(isolated);
    EXPECT_TRUE(isolated->IsMappingActive(kGameplay));
    EXPECT_FALSE(isolated->IsMappingActive(kBlock));
    EXPECT_FALSE(isolated->IsMappingActive(kMissing));
    EXPECT_TRUE(isolated->Changes().empty());
    ASSERT_TRUE(System.EndStep(*other));
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(InputLayers, PriorityChangesPreserveOriginalActivationOrder)
{
    const MappingContext gameplay{.Id = kGameplay, .Bindings = {RightAxis(kYaw, Component::kX, true)}};
    const MappingContext menu{.Id = kMenu, .Bindings = {RightAxis(kPan, Component::kX, true)}};
    const std::array mappings{gameplay, menu};
    const std::array initial{MappingActivation{.Id = kGameplay}, MappingActivation{.Id = kMenu}};
    const auto context = System.CreateContext(mappings, initial);
    ASSERT_TRUE(context);
    Id = *context;
    ASSERT_TRUE(System.SetFocus(Id));
    const auto checkWinner = [&](bool gameplayWins)
    {
        Stick(GamepadStick::kRightStick, {});
        Stick(GamepadStick::kRightStick, {.X = 1.F});
        const auto step = System.BeginStep(Id);
        ASSERT_TRUE(step);
        EXPECT_EQ(step->Value(kYaw), gameplayWins ? 1.F : 0.F);
        EXPECT_EQ(step->Value(kPan), gameplayWins ? 0.F : 1.F);
    };
    const auto setPriority = [&](int priority)
    {
        const std::array<MappingRequest, 1> request{SetMappingPriority{.Id = kGameplay, .Priority = priority}};
        ASSERT_TRUE(System.QueueMappings(Id, request));
        ASSERT_TRUE(System.EndStep(Id));
    };
    ASSERT_NO_FATAL_FAILURE(checkWinner(false));
    ASSERT_NO_FATAL_FAILURE(setPriority(1));
    ASSERT_NO_FATAL_FAILURE(checkWinner(true));
    ASSERT_NO_FATAL_FAILURE(setPriority(0));
    ASSERT_NO_FATAL_FAILURE(checkWinner(false));
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(InputLayers, WholeControl)
{
    auto trigger = TriggerButton();
    trigger.Consume = true;
    const std::array mappings{
        MappingContext{
            .Id = kGameplay,
            .Bindings =
                {
                    RightAxis(kYaw, Component::kX),
                    RightAxis(kPitch, Component::kY),
                    Bind(Describe(kThrottle), DeviceKind::kGamepad, GamepadTrigger::kRightTrigger),
                },
        },
        MappingContext{
            .Id = kCamera,
            .Bindings = {Bind(Describe(kMove), DeviceKind::kGamepad, GamepadStick::kRightStick)},
        },
        MappingContext{.Id = kMenu, .Bindings = {RightAxis(kScroll, Component::kY, true), trigger}},
        MappingContext{
            .Id = kOverlay,
            .Bindings =
                {
                    RightAxis(kScroll, Component::kY),
                    RightAxis(kPan, Component::kX),
                    Bind(Describe(kMove), DeviceKind::kGamepad, GamepadStick::kLeftStick),
                },
        },
        MappingContext{.Id = kBlock, .Block = true, .Bindings = {}},
    };
    const std::array initial{
        MappingActivation{.Id = kGameplay, .Priority = 1},
        MappingActivation{.Id = kCamera, .Priority = 0},
        MappingActivation{.Id = kOverlay, .Priority = 2},
    };
    const auto game = System.CreateContext(mappings, initial);
    ASSERT_TRUE(game);
    Id = *game;
    ASSERT_TRUE(System.SetFocus(Id));
    Stick(GamepadStick::kRightStick, {.X = 0.5F, .Y = 0.5F});
    const auto original = System.BeginStep(Id);
    ASSERT_TRUE(original);
    ASSERT_EQ(original->RawEvents().size(), 1U);
    const auto originalStick = std::get<GamepadStickEvent>(original->RawEvents().front().Payload);
    ASSERT_EQ(original->Changes().size(), 5U);
    constexpr std::array kOrder{kScroll.Key, kPan.Key, kYaw.Key, kPitch.Key, kMove.Key};
    for (std::size_t i = 0; i < kOrder.size(); ++i)
    {
        EXPECT_EQ(original->Changes().subspan(i).front().Key, kOrder.at(i));
    }
    const std::array<MappingRequest, 1> consume{ActivateMapping{.Id = kMenu, .Priority = 3}};
    ASSERT_TRUE(System.QueueMappings(Id, consume));
    ASSERT_TRUE(System.EndStep(Id));
    Stick(GamepadStick::kRightStick, {.X = 1.F});
    Trigger(0.5F);
    Stick(GamepadStick::kLeftStick, {.X = -1.F});
    const auto consumed = System.BeginStep(Id);
    ASSERT_TRUE(consumed);
    EXPECT_TRUE(consumed->Canceled(kYaw));
    EXPECT_TRUE(consumed->Canceled(kPitch));
    EXPECT_TRUE(consumed->Canceled(kMove));
    EXPECT_FALSE(consumed->Held(kThrottle));
    EXPECT_FALSE(consumed->Held(kInteract));
    EXPECT_EQ(consumed->Value(kMove), (Axis2{.X = -1.F}));
    ASSERT_EQ(consumed->RawEvents().size(), 3U);
    EXPECT_EQ(std::get<GamepadStickEvent>(consumed->RawEvents().front().Payload).Value.X, 1.F);
    EXPECT_EQ(std::get<GamepadTriggerEvent>(consumed->RawEvents().subspan(1).front().Payload).Value, 0.5F);
    EXPECT_EQ(std::get<GamepadStickEvent>(consumed->RawEvents().back().Payload).Stick, GamepadStick::kLeftStick);
    const std::array<MappingRequest, 2> block{DeactivateMapping{kMenu}, ActivateMapping{.Id = kBlock, .Priority = 4}};
    ASSERT_TRUE(System.QueueMappings(Id, block));
    ASSERT_TRUE(System.EndStep(Id));
    Stick(GamepadStick::kLeftStick, {.Y = 1.F});
    const auto blocked = System.BeginStep(Id);
    ASSERT_TRUE(blocked);
    EXPECT_FALSE(blocked->Held(kMove));
    EXPECT_TRUE(blocked->Canceled(kMove));
    ASSERT_EQ(blocked->RawEvents().size(), 1U);
    const std::array<MappingRequest, 1> unblock{DeactivateMapping{kBlock}};
    ASSERT_TRUE(System.QueueMappings(Id, unblock));
    ASSERT_TRUE(System.EndStep(Id));
    // 单分量经过零，整个摇杆仍然偏转。
    Stick(GamepadStick::kRightStick, {.Y = 1.F});
    Stick(GamepadStick::kRightStick, {.X = 0.5F, .Y = 0.5F});
    const auto gated = System.BeginStep(Id);
    ASSERT_TRUE(gated);
    EXPECT_TRUE(gated->Changes().empty());
    ASSERT_TRUE(System.EndStep(Id));
    Stick(GamepadStick::kRightStick, {.X = 0.05F});
    Stick(GamepadStick::kRightStick, {.X = 0.5F, .Y = 0.5F});
    const auto restored = System.BeginStep(Id);
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored->RawEvents().size(), 2U);
    const auto restoredStick = std::get<GamepadStickEvent>(restored->RawEvents().back().Payload);
    EXPECT_EQ(restoredStick.Stick, originalStick.Stick);
    EXPECT_EQ(restoredStick.Value, originalStick.Value);
    ASSERT_EQ(restored->Changes().size(), kOrder.size());
    for (std::size_t i = 0; i < kOrder.size(); ++i)
    {
        EXPECT_EQ(restored->Changes().subspan(i).front().Key, kOrder.at(i));
    }
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(InputLayers, BatchBoundariesAndActionOrder)
{
    for (const bool reverseRegistration : {false, true})
    {
        std::array mappings{
            MappingContext{.Id = kGameplay, .Bindings = {KeyAxis(PhysicalKey::kW, Component::kY, 1.F)}},
            MappingContext{.Id = kMenu, .Bindings = {TriggerButton()}},
        };
        if (reverseRegistration)
        {
            std::ranges::reverse(mappings);
        }
        const std::array initial{
            MappingActivation{.Id = kGameplay, .Priority = 1},
            MappingActivation{.Id = kMenu, .Priority = 1},
        };
        const auto game = System.CreateContext(mappings, initial);
        ASSERT_TRUE(game);
        Id = *game;
        ASSERT_TRUE(System.SetFocus(Id));
        Key(PhysicalKey::kW, true);
        Trigger(1.F);
        const auto before = System.BeginStep(Id);
        ASSERT_TRUE(before);
        const std::array<MappingRequest, 2> deactivate{DeactivateMapping{kGameplay}, DeactivateMapping{kMenu}};
        const std::array<MappingRequest, 2> reactivate{
            ActivateMapping{.Id = kMenu, .Priority = 1},
            ActivateMapping{.Id = kGameplay, .Priority = 1},
        };
        ASSERT_TRUE(System.QueueMappings(Id, deactivate));
        ASSERT_TRUE(System.QueueMappings(Id, reactivate));
        ASSERT_TRUE(System.EndStep(Id));
        Key(PhysicalKey::kW, true);
        Trigger(1.F);
        const auto after = System.BeginStep(Id);
        ASSERT_TRUE(after);
        EXPECT_TRUE(after->IsMappingActive(kGameplay));
        EXPECT_TRUE(after->IsMappingActive(kMenu));
        ASSERT_EQ(after->Changes().size(), 2U);
        EXPECT_EQ(after->Changes().front().Key, kInteract.Key);
        EXPECT_EQ(after->Changes().back().Key, kMove.Key);
        EXPECT_TRUE(after->Canceled(kMove));
        EXPECT_TRUE(after->Canceled(kInteract));
        ASSERT_TRUE(System.EndStep(Id));
        Key(PhysicalKey::kW, false);
        Trigger(0.F);
        Key(PhysicalKey::kW, true);
        Trigger(1.F);
        const auto restored = System.BeginStep(Id);
        ASSERT_TRUE(restored);
        EXPECT_TRUE(restored->Held(kMove));
        EXPECT_TRUE(restored->Pressed(kInteract));
        ASSERT_TRUE(System.EndStep(Id));
        Key(PhysicalKey::kW, false);
        Trigger(0.F);
        ASSERT_TRUE(System.DestroyContext(Id));
    }
}

TEST_F(InputLayers, PreserveOtherContributionsAndPendingEvents)
{
    const std::array mappings{
        MappingContext{.Id = kGameplay, .Bindings = {TriggerButton(), KeyAxis(PhysicalKey::kW, Component::kY, 1.F)}},
        MappingContext{
            .Id = kMenu,
            .Bindings =
                {
                    Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE),
                    Bind(Describe(kMove), DeviceKind::kGamepad, GamepadStick::kLeftStick),
                },
        },
    };
    const std::array initial{
        MappingActivation{.Id = kGameplay, .Priority = 0},
        MappingActivation{.Id = kMenu, .Priority = 1},
    };
    const auto game = System.CreateContext(mappings, initial);
    ASSERT_TRUE(game);
    Id = *game;
    ASSERT_TRUE(System.SetFocus(Id));
    Key(PhysicalKey::kE, true);
    Key(PhysicalKey::kW, true);
    Trigger(1.F);
    ASSERT_TRUE(System.BeginStep(Id));
    const std::array<MappingRequest, 1> deactivate{DeactivateMapping{kGameplay}};
    ASSERT_TRUE(System.QueueMappings(Id, deactivate));
    Stick(GamepadStick::kLeftStick, {.X = 1.F});
    ASSERT_TRUE(System.EndStep(Id));
    const auto after = System.BeginStep(Id);
    ASSERT_TRUE(after);
    EXPECT_TRUE(after->Held(kInteract));
    EXPECT_TRUE(after->Changes(kInteract).empty());
    ASSERT_EQ(after->Changes().size(), 2U);
    EXPECT_EQ(std::get<Axis2>(after->Changes().front().Value), (Axis2{.X = 1.F, .Y = 1.F}));
    EXPECT_EQ(std::get<Axis2>(after->Changes().back().Value), (Axis2{.X = 1.F}));
    EXPECT_FALSE(after->Canceled(kMove));
    ASSERT_EQ(after->RawEvents().size(), 1U);
    ASSERT_TRUE(System.EndStep(Id));
}
} // namespace
} // namespace pg::input::test
