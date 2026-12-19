#include <InputAction.h>
#include <InputEvent.h>
#include <concepts>
#include <gtest/gtest.h>
#include <string>
#include <utility>

namespace pg::input
{
namespace
{
template <class T>
concept CanDeclareDelta = requires { typename Action<T, Behavior::kDelta>; };

static_assert(std::to_underlying(PhysicalKey::kE) == 0x08);
static_assert(!CanDeclareDelta<bool>);
static_assert(!CanDeclareDelta<int>);
static_assert(CanDeclareDelta<float>);
static_assert(CanDeclareDelta<Axis2>);

TEST(InputAction, TypedDefinition)
{
    // 这里保留计划中面向调用者的声明示例及其变量名。
    // NOLINTNEXTLINE(readability-identifier-naming)
    constexpr Action<bool, Behavior::kState> interact{"OriginGame.Interact"};
    static_assert(std::same_as<decltype(interact)::ValueType, bool>);
    EXPECT_EQ(Describe(interact).Key, "OriginGame.Interact");
    EXPECT_EQ(Describe(interact).Type, ValueKind::kBool);
    EXPECT_EQ(Describe(interact).Mode, Behavior::kState);
    std::string key{"LookX"};
    const auto look = Describe(Action<float, Behavior::kDelta>{key});
    key.front() = 'B';
    EXPECT_EQ(look.Key, "LookX");
    EXPECT_EQ(look.Type, ValueKind::kFloat);
    EXPECT_EQ(look.Mode, Behavior::kDelta);
    EXPECT_EQ(Describe(Action<Axis2, Behavior::kState>{"Move"}).Type, ValueKind::kAxis2);
}
} // namespace
} // namespace pg::input
