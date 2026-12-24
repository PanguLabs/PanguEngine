#include "../Input/InputFixture.h"
#include "DesktopEvents.h"
#include "GamepadSource.h"
#include "InputAction.h"
#include "InputEvent.h"
#include "MacGamepad.h"
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace pg::app::detail
{
namespace
{
using namespace input;
using namespace input::test;
using enum MacGamepadChangeKind;

constexpr std::uint64_t kFirstDevice = 10;
constexpr std::uint64_t kSecondDevice = 20;
constexpr std::uint64_t kReplacement = 30;
constexpr DeviceId kFirstSlot{16};
constexpr DeviceId kSecondSlot{17};

PadSample Sample(std::string name, bool held = false)
{
    return {
        .Connected = true,
        .Buttons = held ? GamepadButtonMask(GamepadButton::kFaceSouth) : std::uint16_t{},
        .Name = std::move(name),
    };
}

struct RecordedGamepads final : MacGamepadBackend
{
    std::vector<MacGamepadChange> Pending;
    std::vector<MacGamepadChange> Drain() override { return std::exchange(Pending, {}); }
};

struct MacGamepad : InputFixture
{
    MacGamepad()
        : MacGamepad(std::make_unique<RecordedGamepads>())
    {
    }

    void Report(std::uint64_t device, MacGamepadChangeKind kind, PadSample sample = {}) const
    {
        Recorded.Pending.push_back({.Device = device, .Kind = kind, .Sample = std::move(sample)});
    }

    void Poll()
    {
        ASSERT_TRUE(Events.PollGamepads(Source));
        for (auto& item : Events.Drain())
        {
            auto& event = std::get<Event>(item);
            EXPECT_FALSE(event.WindowId);
            ASSERT_TRUE(System.Submit(std::move(event), Id));
        }
    }

    RecordedGamepads& Recorded;
    MacGamepadSource Source;
    DesktopEvents Events;

private:
    explicit MacGamepad(std::unique_ptr<RecordedGamepads> recorded)
        : Recorded(*recorded)
        , Source(std::move(recorded))
    {
    }
};

TEST_F(MacGamepad, Reconnect)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    Report(kSecondDevice, kConnect);
    Report(kFirstDevice, kConnect, Sample("first", true));
    Poll();
    const auto initial = System.BeginStep(Id);
    ASSERT_TRUE(initial);
    ASSERT_EQ(initial->RawEvents().size(), 1U);
    EXPECT_EQ(initial->RawEvents().front().DeviceId, kFirstSlot);
    const auto* connected = std::get_if<DeviceConnectedEvent>(&initial->RawEvents().front().Payload);
    ASSERT_NE(connected, nullptr);
    EXPECT_EQ(connected->Sample.Name, "first");
    EXPECT_FALSE(initial->Held(kInteract));
    EXPECT_EQ(initial->PressCount(kInteract), 0U);
    ASSERT_TRUE(System.EndStep(Id));

    Report(kFirstDevice, kInput, Sample("first"));
    Report(kFirstDevice, kInput, Sample("first", true));
    Poll();
    const auto active = System.BeginStep(Id);
    ASSERT_TRUE(active);
    EXPECT_EQ(active->PressCount(kInteract), 1U);
    ASSERT_TRUE(System.EndStep(Id));

    Report(kFirstDevice, kDisconnect);
    Report(kReplacement, kConnect, Sample("replacement", true));
    Report(kFirstDevice, kInput, Sample("first"));
    Poll();
    const auto reconnect = System.BeginStep(Id);
    ASSERT_TRUE(reconnect);
    const auto events = reconnect->RawEvents();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events.front().DeviceId, kFirstSlot);
    EXPECT_TRUE(std::holds_alternative<DeviceDisconnectedEvent>(events.front().Payload));
    EXPECT_EQ(events.back().DeviceId, kFirstSlot);
    const auto* connectedAgain = std::get_if<DeviceConnectedEvent>(&events.back().Payload);
    ASSERT_NE(connectedAgain, nullptr);
    EXPECT_EQ(connectedAgain->Sample.Name, "replacement");
    EXPECT_FALSE(reconnect->Held(kInteract));
    EXPECT_EQ(reconnect->PressCount(kInteract), 0U);
    ASSERT_TRUE(System.EndStep(Id));

    const auto current = Source.Read(0);
    ASSERT_TRUE(current);
    EXPECT_EQ(*current, Sample("replacement", true));
    Report(kReplacement, kInput, Sample("replacement"));
    Report(kReplacement, kInput, Sample("replacement", true));
    Poll();
    const auto pressed = System.BeginStep(Id);
    ASSERT_TRUE(pressed);
    EXPECT_TRUE(pressed->Held(kInteract));
    EXPECT_EQ(pressed->PressCount(kInteract), 1U);
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(MacGamepad, TwoDevices)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    Report(kFirstDevice, kConnect, Sample("one"));
    Report(kFirstDevice, kInput, Sample("one", true));
    Report(kSecondDevice, kConnect, Sample("two"));
    Report(kSecondDevice, kInput, Sample("two", true));
    Poll();
    const auto initial = System.BeginStep(Id);
    ASSERT_TRUE(initial);
    const auto events = initial->RawEvents();
    ASSERT_EQ(events.size(), 4U);
    for (const auto& event : events.first<2>())
    {
        EXPECT_EQ(event.DeviceId, kFirstSlot);
    }
    for (const auto& event : events.last<2>())
    {
        EXPECT_EQ(event.DeviceId, kSecondSlot);
    }
    EXPECT_TRUE(initial->Held(kInteract));
    EXPECT_EQ(initial->PressCount(kInteract), 1U);
    ASSERT_TRUE(System.EndStep(Id));

    Report(kFirstDevice, kDisconnect);
    Poll();
    const auto remaining = System.BeginStep(Id);
    ASSERT_TRUE(remaining);
    ASSERT_EQ(remaining->RawEvents().size(), 1U);
    EXPECT_EQ(remaining->RawEvents().front().DeviceId, kFirstSlot);
    EXPECT_TRUE(remaining->Held(kInteract));
    EXPECT_FALSE(remaining->Canceled(kInteract));
    ASSERT_TRUE(System.EndStep(Id));

    Report(kSecondDevice, kDisconnect);
    Poll();
    const auto disconnected = System.BeginStep(Id);
    ASSERT_TRUE(disconnected);
    EXPECT_FALSE(disconnected->Held(kInteract));
    EXPECT_TRUE(disconnected->Canceled(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
}
} // namespace
} // namespace pg::app::detail
