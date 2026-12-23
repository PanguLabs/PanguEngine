#include "../Input/InputFixture.h"
#include "DesktopEvents.h"
#include "GamepadSource.h"
#include "InputAction.h"
#include "InputEvent.h"
#include "Result.h"
#include "Win32Input.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <utility>
#include <variant>
#include <winerror.h>

namespace pg::app::detail
{
namespace
{
using namespace input;
using namespace input::test;

struct SampleSource final : GamepadSource
{
    std::array<PadSample, 4> Slots{};
    std::optional<std::uint32_t> FailedSlot;
    Result<PadSample> Read(std::uint32_t slot) override
    {
        if (slot == FailedSlot)
        {
            return InputError(ERROR_GEN_FAILURE);
        }
        return Slots.at(slot);
    }
};

struct DesktopPad : InputFixture
{
    void Poll()
    {
        ASSERT_TRUE(Events.PollGamepads(Source));
        for (auto& event : Events.Drain())
        {
            auto& sample = std::get<Event>(event);
            EXPECT_FALSE(sample.WindowId);
            ASSERT_TRUE(System.Submit(std::move(sample), Id));
        }
    }
    SampleSource Source;
    DesktopEvents Events;
};

TEST_F(DesktopPad, HeldReconnect)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    Poll();
    auto& pad = Source.Slots.front();
    pad = {
        .Connected = true,
        .Buttons = GamepadButtonMask(GamepadButton::kFaceSouth),
        .RightStick = {.X = 12345, .Y = 0},
        .Name = "pad",
    };
    Poll();
    Poll();
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    EXPECT_EQ(first->PressCount(kInteract), 0U);
    ASSERT_EQ(first->RawEvents().size(), 1U);
    const auto& connection = first->RawEvents().front();
    EXPECT_EQ(connection.DeviceId, 16U);
    const auto* snapshot = std::get_if<DeviceConnectedEvent>(&connection.Payload);
    ASSERT_NE(snapshot, nullptr);
    EXPECT_EQ(snapshot->Sample.Controls.size(), 18U);
    EXPECT_EQ(snapshot->Sample.Name, "pad");
    const auto& stick = std::get<GamepadStickEvent>(snapshot->Sample.Controls.back());
    EXPECT_EQ(stick.Stick, GamepadStick::kRightStick);
    EXPECT_FLOAT_EQ(stick.Value.X, 12345.F / 32767.F);
    ASSERT_TRUE(System.EndStep(Id));
    pad = {.Connected = true, .Name = "pad"};
    Poll();
    pad.Buttons = GamepadButtonMask(GamepadButton::kFaceSouth);
    Poll();
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->PressCount(kInteract), 1U);
    ASSERT_TRUE(System.EndStep(Id));
    pad = {};
    Poll();
    Poll();
    const auto lost = System.BeginStep(Id);
    ASSERT_TRUE(lost);
    EXPECT_TRUE(lost->Canceled(kInteract));
    ASSERT_EQ(lost->RawEvents().size(), 1U);
    ASSERT_TRUE(System.EndStep(Id));
    pad = {.Connected = true, .Buttons = GamepadButtonMask(GamepadButton::kFaceSouth), .Name = "replacement"};
    auto& other = Source.Slots.at(1);
    other.Connected = true;
    Poll();
    const auto reconnect = System.BeginStep(Id);
    ASSERT_TRUE(reconnect);
    EXPECT_FALSE(reconnect->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
    pad.Buttons = 0;
    Poll();
    pad.Buttons = other.Buttons = GamepadButtonMask(GamepadButton::kFaceSouth);
    Poll();
    pad = {};
    Poll();
    const auto remaining = System.BeginStep(Id);
    ASSERT_TRUE(remaining);
    EXPECT_TRUE(remaining->Held(kInteract));
    EXPECT_FALSE(remaining->Canceled(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(DesktopPad, AxisSample)
{
    auto& pad = Source.Slots.back();
    pad.Connected = true;
    ASSERT_TRUE(Events.PollGamepads(Source));
    ASSERT_EQ(Events.Drain().size(), 1U);
    constexpr std::uint16_t kUnknownButtonBit = 0x8000;
    constexpr std::uint16_t kFaceButtons =
        GamepadButtonMask(GamepadButton::kFaceNorth) | GamepadButtonMask(GamepadButton::kFaceSouth);
    pad.Buttons = kFaceButtons | kUnknownButtonBit;
    pad.LeftTrigger = 1;
    pad.RightTrigger = 255;
    pad.LeftStick = {.X = -32768, .Y = 32767};
    ASSERT_TRUE(Events.PollGamepads(Source));
    const auto changes = Events.Drain();
    ASSERT_EQ(changes.size(), 5U);
    const auto payload = [&](std::size_t index) -> const EventPayload&
    { return std::get<Event>(changes.at(index)).Payload; };
    EXPECT_EQ(std::get<GamepadButtonEvent>(payload(0)).Button, GamepadButton::kFaceSouth);
    EXPECT_EQ(std::get<GamepadButtonEvent>(payload(1)).Button, GamepadButton::kFaceNorth);
    EXPECT_FLOAT_EQ(std::get<GamepadTriggerEvent>(payload(2)).Value, 1.F / 255.F);
    EXPECT_FLOAT_EQ(std::get<GamepadTriggerEvent>(payload(3)).Value, 1.F);
    const auto& stick = std::get<GamepadStickEvent>(payload(4));
    EXPECT_EQ(stick.Value, (Axis2{-1.F, 1.F}));
    pad.LeftStick.X = 1;
    ASSERT_TRUE(Events.PollGamepads(Source));
    const auto single = Events.Drain();
    const auto stickSamples = single.size();
    ASSERT_EQ(stickSamples, 1U);
    const auto& event = std::get<Event>(single.front());
    EXPECT_EQ(event.DeviceId, 19U);
    EXPECT_EQ(std::get<GamepadStickEvent>(event.Payload).Value, (Axis2{1.F / 32767.F, 1.F}));
}
TEST_F(DesktopPad, SamplingFailureCanRetry)
{
    Source.Slots.front().Connected = true;
    Source.FailedSlot = 2;
    const auto failure = Events.PollGamepads(Source);
    ASSERT_FALSE(failure);
    EXPECT_EQ(failure.error(), InputError(ERROR_GEN_FAILURE).error());
    EXPECT_TRUE(Events.Drain().empty());
    Source.FailedSlot.reset();
    ASSERT_TRUE(Events.PollGamepads(Source));
    const auto retry = Events.Drain();
    ASSERT_EQ(retry.size(), 1U);
    EXPECT_TRUE(std::holds_alternative<DeviceConnectedEvent>(std::get<Event>(retry.front()).Payload));
}
} // namespace
} // namespace pg::app::detail
