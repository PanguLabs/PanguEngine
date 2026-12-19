#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputFixture.h"
#include "InputMapping.h"
#include <array>
#include <cstddef>
#include <gtest/gtest.h>
#include <limits>
#include <variant>

namespace pg::input::test
{
namespace
{
using InputStep = InputFixture;
template <class A>
concept CountsPresses = requires(const StepView step, A action) { step.PressCount(action); };
template <class A>
concept QueriesHeld = requires(const StepView step, A action) { step.Held(action); };
static_assert(!CountsPresses<decltype(kMove)>);
static_assert(!QueriesHeld<decltype(kLook)>);

Binding InteractBinding() { return Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE); }

Binding LookBinding() { return Bind(Describe(kLook), DeviceKind::kMouse, MouseAxis::kMotion); }

TEST_F(InputStep, CountsAndOrder)
{
    Open({InteractBinding()});
    Key(PhysicalKey::kE, true);
    Key(PhysicalKey::kE, false);
    Key(PhysicalKey::kE, true);
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    const auto step = *first;
    EXPECT_EQ(step.PressCount(kInteract), 2U);
    EXPECT_TRUE(step.Pressed(kInteract));
    EXPECT_TRUE(step.Released(kInteract));
    EXPECT_TRUE(step.Held(kInteract));
    EXPECT_FALSE(step.Canceled(kInteract));
    EXPECT_EQ(step.Value(kMove), Axis2{});
    EXPECT_TRUE(step.Changes(kMove).empty());
    ASSERT_EQ(step.Changes().size(), 3U);
    EXPECT_EQ(step.Changes().front().Kind, ChangeKind::kPressed);
    EXPECT_EQ(step.Changes().subspan(1).front().Kind, ChangeKind::kReleased);
    EXPECT_EQ(step.Changes().back().Kind, ChangeKind::kPressed);
    EXPECT_FALSE(System.BeginStep(Id));
    EXPECT_FALSE(System.DestroyContext(Id));
    ASSERT_TRUE(System.EndStep(Id));
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Held(kInteract));
    EXPECT_FALSE(next->Pressed(kInteract));
    EXPECT_FALSE(next->Released(kInteract));
    EXPECT_EQ(next->PressCount(kInteract), 0U);
    EXPECT_TRUE(next->RawEvents().empty());
    EXPECT_TRUE(next->Changes().empty());
    ASSERT_TRUE(System.EndStep(Id));
    EXPECT_TRUE(System.DestroyContext(Id));
    EXPECT_FALSE(System.BeginStep(Id));
}

TEST_F(InputStep, OpposingDeltasAndBorrowedSnapshot)
{
    Open({LookBinding()});
    Send(MouseMotionEvent{{.X = 4.F, .Y = 0.F}});
    Send(MouseMotionEvent{{.X = -4.F, .Y = 0.F}});
    const auto first = System.BeginStep(Id);
    ASSERT_TRUE(first);
    const auto step = *first;
    EXPECT_FLOAT_EQ(step.Value(kLook).X, 0.F);
    ASSERT_EQ(step.RawEvents().size(), 2U);
    ASSERT_EQ(step.Changes(kLook).size(), 2U);
    EXPECT_EQ(std::get<Axis2>(step.Changes(kLook).front().Value).X, 4.F);
    EXPECT_EQ(std::get<Axis2>(step.Changes(kLook).back().Value).X, -4.F);
    ASSERT_TRUE(System.EndStep(Id));
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    Send(MouseMotionEvent{{.X = 3.F, .Y = 0.F}});
    EXPECT_TRUE(next->Changes().empty());
    EXPECT_TRUE(next->RawEvents().empty());
    EXPECT_EQ(next->Value(kLook), Axis2{});
    ASSERT_TRUE(System.EndStep(Id));
    const auto third = System.BeginStep(Id);
    ASSERT_TRUE(third);
    ASSERT_EQ(third->RawEvents().size(), 1U);
    EXPECT_EQ(third->Value(kLook).X, 3.F);
}

TEST_F(InputStep, DigitalSourcesReleaseIndependently)
{
    Open({InteractBinding()});
    for (const auto device : {1U, 2U})
    {
        Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true}, device);
    }
    Key(PhysicalKey::kE, false);
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    EXPECT_EQ(step->PressCount(kInteract), 1U);
    EXPECT_FALSE(step->Released(kInteract));
    EXPECT_TRUE(step->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
    Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = false}, 2);
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->Released(kInteract));
    EXPECT_FALSE(next->Held(kInteract));
}

TEST_F(InputStep, DeltaSumPreservesSmallMotionAndRecoversFromOverflow)
{
    Open({LookBinding()});
    constexpr float kLarge = 16777216.F;
    constexpr float kMax = std::numeric_limits<float>::max();
    constexpr std::array kDeltas{
        Axis2{.X = kLarge, .Y = kMax},
        Axis2{.X = 1.F, .Y = kMax},
        Axis2{.X = -kLarge, .Y = -kMax},
    };
    for (const auto delta : kDeltas)
    {
        Send(MouseMotionEvent{.Delta = delta});
    }
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    const auto changes = step->Changes(kLook);
    ASSERT_EQ(changes.size(), kDeltas.size());
    std::size_t index{};
    for (const auto& change : changes)
    {
        EXPECT_EQ(change.Kind, ChangeKind::kValueChanged);
        EXPECT_EQ(std::get<Axis2>(change.Value), kDeltas.at(index++));
    }
    EXPECT_EQ(step->Value(kLook).X, 1.F);
    EXPECT_EQ(step->Value(kLook).Y, kMax);
    ASSERT_TRUE(System.EndStep(Id));
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->Value(kLook), Axis2{});
    EXPECT_TRUE(next->Changes(kLook).empty());
}

TEST_F(InputStep, ScaledDeltasSaturateOnlyWhenPublished)
{
    auto binding = LookBinding();
    constexpr float kScale = 3e38F;
    constexpr float kMax = std::numeric_limits<float>::max();
    binding.Scale = kScale;
    Open({binding});
    Send(MouseMotionEvent{{.X = 2.F, .Y = -2.F}});
    Send(MouseMotionEvent{{.X = -2.F, .Y = 1.F}});
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    const auto changes = step->Changes(kLook);
    ASSERT_EQ(changes.size(), 2U);
    EXPECT_EQ(std::get<Axis2>(changes.front().Value), (Axis2{.X = kMax, .Y = -kMax}));
    EXPECT_EQ(std::get<Axis2>(changes.back().Value), (Axis2{.X = -kMax, .Y = kScale}));
    EXPECT_EQ(step->Value(kLook), (Axis2{.X = 0.F, .Y = -kScale}));
    ASSERT_TRUE(System.EndStep(Id));
    Send(MouseMotionEvent{{.X = 1.F, .Y = -1.F}});
    Send(MouseMotionEvent{{.X = 1.F, .Y = -1.F}});
    const auto next = System.BeginStep(Id);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->Value(kLook), (Axis2{.X = kMax, .Y = -kMax}));
}

TEST_F(InputStep, QueueGrowthPreservesSequenceAndEdges)
{
    Open({LookBinding(), InteractBinding()});
    constexpr int kEvents = 777;
    for (int index = 0; index < kEvents; ++index)
    {
        const int time = (kEvents - index) / 2;
        if (index % 13 == 0)
        {
            Send(KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = index % 2 == 0}, 1, time);
        }
        else
        {
            Send(MouseMotionEvent{{.X = 2.F, .Y = 0.F}}, 2, time);
        }
    }
    const auto step = System.BeginStep(Id);
    ASSERT_TRUE(step);
    for (int reader = 0; reader < 2; ++reader)
    {
        ASSERT_EQ(step->RawEvents().size(), kEvents);
        ASSERT_EQ(step->Changes().size(), kEvents);
        auto sequence = step->RawEvents().front().Sequence;
        std::size_t index{};
        for (const auto& event : step->RawEvents())
        {
            EXPECT_EQ(event.Sequence, sequence++);
            const bool key = index % 13 == 0;
            EXPECT_EQ(std::holds_alternative<KeyEvent>(event.Payload), key);
            EXPECT_EQ(step->Changes().subspan(index).front().Key, key ? kInteract.Key : kLook.Key);
            ++index;
        }
        EXPECT_EQ(step->Value(kLook).X, 2.F * (kEvents - 60));
    }
}
} // namespace
} // namespace pg::input::test
