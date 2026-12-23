#include "DesktopEvents.h"
#include "GamepadSource.h"
#include <InputEvent.h>
#include <Result.h>
#include <Window.h>
#include <cstdint>
#include <gtest/gtest.h>
#include <utility>
#include <variant>

namespace pg::app::detail
{
namespace
{
class SamplePad final : public GamepadSource
{
public:
    [[nodiscard]] Result<PadSample> Read(std::uint32_t slot) override { return slot == 0 ? Sample : PadSample{}; }

    PadSample Sample{};
};

TEST(DesktopOrder, MixedBatch)
{
    DesktopEvents events;
    const window::Metrics metrics{.Id = 17};
    ASSERT_TRUE(events.OnWindow({.Actual = metrics, .Kind = window::EventKind::kFocusLost, .Timestamp = {}}));
    events.Push(input::Event{
        .Timestamp = {},
        .DeviceId = 1,
        .WindowId = metrics.Id,
        .Payload = input::KeyEvent{.Physical = input::PhysicalKey::kA, .Logical = U'a', .Down = true},
    });
    ASSERT_TRUE(events.OnWindow({
        .Actual = metrics,
        .Kind = window::EventKind::kConfirmation,
        .Timestamp = {},
        .Ack = window::Confirmation{.Token = 23, .Actual = metrics, .Outcome = window::Outcome::kSucceeded},
    }));

    const auto batch = events.Drain();
    ASSERT_EQ(batch.size(), 3U);
    const auto* focus = std::get_if<window::WindowEvent>(&batch.front());
    ASSERT_NE(focus, nullptr);
    EXPECT_EQ(focus->Kind, window::EventKind::kFocusLost);
    const auto* keyboard = std::get_if<input::Event>(&batch.at(1));
    ASSERT_NE(keyboard, nullptr);
    EXPECT_EQ(keyboard->WindowId, metrics.Id);
    const auto* key = std::get_if<input::KeyEvent>(&keyboard->Payload);
    ASSERT_NE(key, nullptr);
    EXPECT_EQ(key->Physical, input::PhysicalKey::kA);
    EXPECT_TRUE(key->Down);
    const auto* confirmation = std::get_if<window::WindowEvent>(&batch.back());
    ASSERT_NE(confirmation, nullptr);
    EXPECT_EQ(confirmation->Kind, window::EventKind::kConfirmation);
    EXPECT_EQ(confirmation->Ack.transform([](const window::Confirmation& ack) { return ack.Token; }), 23U);
    EXPECT_TRUE(events.Drain().empty());

    SamplePad pad;
    pad.Sample = {
        .Connected = true,
        .Buttons = 1U << std::to_underlying(input::GamepadButton::kFaceSouth),
        .Name = "pad",
    };
    ASSERT_TRUE(events.PollGamepads(pad));
    const auto connected = events.Drain();
    ASSERT_EQ(connected.size(), 1U);
    const auto& first = std::get<input::Event>(connected.front());
    EXPECT_FALSE(first.WindowId);
    const auto* snapshot = std::get_if<input::DeviceConnectedEvent>(&first.Payload);
    ASSERT_NE(snapshot, nullptr);
    ASSERT_EQ(snapshot->Sample.Controls.size(), 18U);
    const auto* initial = std::get_if<input::GamepadButtonEvent>(&snapshot->Sample.Controls.front());
    ASSERT_NE(initial, nullptr);
    EXPECT_EQ(initial->Button, input::GamepadButton::kFaceSouth);
    EXPECT_TRUE(initial->Down);

    ASSERT_TRUE(events.PollGamepads(pad));
    EXPECT_TRUE(events.Drain().empty());
    pad.Sample.Buttons = 0;
    ASSERT_TRUE(events.PollGamepads(pad));
    const auto changed = events.Drain();
    ASSERT_EQ(changed.size(), 1U);
    const auto& next = std::get<input::Event>(changed.front());
    EXPECT_EQ(next.DeviceId, first.DeviceId);
    const auto* edge = std::get_if<input::GamepadButtonEvent>(&next.Payload);
    ASSERT_NE(edge, nullptr);
    EXPECT_EQ(edge->Button, input::GamepadButton::kFaceSouth);
    EXPECT_FALSE(edge->Down);
}
} // namespace
} // namespace pg::app::detail
