#pragma once

#include <concepts>
#include <cstdint>
#include <string>
#include <string_view>

namespace pg::input
{
enum class Behavior : std::uint8_t
{
    kState,
    kDelta,
};
struct Axis2
{
    float X{};
    float Y{};
    bool operator==(const Axis2&) const = default;
};
enum class ValueKind : std::uint8_t
{
    kBool,
    kFloat,
    kAxis2,
};

template <class T>
concept ActionValue = std::same_as<T, bool> || std::same_as<T, float> || std::same_as<T, Axis2>;

template <ActionValue T, Behavior B>
    requires(B == Behavior::kState || (B == Behavior::kDelta && !std::same_as<T, bool>))
struct Action
{
    using ValueType = T;
    std::string_view Key;
};

struct ActionDefinition
{
    std::string Key;
    ValueKind Type{};
    Behavior Mode{};
};

template <ActionValue T, Behavior B>
[[nodiscard]] ActionDefinition Describe(Action<T, B> action)
{
    constexpr auto kType = []
    {
        if constexpr (std::same_as<T, bool>)
        {
            return ValueKind::kBool;
        }
        else if constexpr (std::same_as<T, float>)
        {
            return ValueKind::kFloat;
        }
        else
        {
            return ValueKind::kAxis2;
        }
    }();
    return {.Key = std::string(action.Key), .Type = kType, .Mode = B};
}
} // namespace pg::input
