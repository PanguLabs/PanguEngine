#pragma once

#include <InputAction.h>
#include <InputEvent.h>
#include <PanguInputExport.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>

namespace pg::input
{
using ContextId = std::uint64_t;
struct MappingId;
enum class ChangeKind : std::uint8_t
{
    kPressed,
    kReleased,
    kValueChanged,
    kCanceled,
};
enum class CancelReason : std::uint8_t
{
    kFocusLost,
    kDeviceDisconnected,
    kMappingDeactivated,
    kMappingBlocked,
    kCaptureLost,
    kSessionSuspended,
    kSystemCanceled,
};
using ChangeValue = std::variant<bool, float, Axis2>;
struct Change
{
    std::string_view Key;
    ChangeKind Kind{};
    ChangeValue Value;
    std::optional<CancelReason> Reason;
};

namespace detail
{
struct StepSnapshot;
}

// 在宿主线程借用，只在对应 BeginStep 成功后至 EndStep 之间有效，包括返回的 span 和动作键。
class PG_INPUT_API StepView final
{
public:
    [[nodiscard]] std::span<const Event> RawEvents() const noexcept;
    [[nodiscard]] bool IsMappingActive(MappingId id) const noexcept;
    [[nodiscard]] std::span<const Change> Changes() const noexcept;

    template <ActionValue T, Behavior B>
    [[nodiscard]] std::span<const Change> Changes(Action<T, B> action) const noexcept
    {
        return ChangesFor(action.Key);
    }

    template <ActionValue T, Behavior B>
    [[nodiscard]] T Value(Action<T, B> action) const noexcept
    {
        const auto* value = std::get_if<T>(FindValue(action.Key));
        return value ? *value : T{};
    }

    template <ActionValue T>
    [[nodiscard]] bool Held(Action<T, Behavior::kState> action) const noexcept
    {
        return Value(action) != T{};
    }

    template <ActionValue T, Behavior B>
    [[nodiscard]] bool Canceled(Action<T, B> action) const noexcept
    {
        return std::ranges::contains(Changes(action), ChangeKind::kCanceled, &Change::Kind);
    }

    [[nodiscard]] bool Pressed(Action<bool, Behavior::kState> action) const noexcept;
    [[nodiscard]] bool Released(Action<bool, Behavior::kState> action) const noexcept;
    [[nodiscard]] std::size_t PressCount(Action<bool, Behavior::kState> action) const noexcept;

private:
    friend class InputSystem;
    explicit StepView(const detail::StepSnapshot& snapshot)
        : Snapshot(&snapshot)
    {
    }
    [[nodiscard]] std::span<const Change> ChangesFor(std::string_view key) const noexcept;
    [[nodiscard]] const ChangeValue* FindValue(std::string_view key) const noexcept;
    const detail::StepSnapshot* Snapshot;
};
} // namespace pg::input
