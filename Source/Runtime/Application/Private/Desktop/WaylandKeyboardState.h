#pragma once

#include "NativeView.h"
#include <bitset>
#include <chrono>
#include <cstdint>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <xkbcommon/xkbcommon.h>

namespace pg::app::detail
{
struct WaylandKeyboardState
{
    std::unique_ptr<xkb_state, decltype(&xkb_state_unref)> Layout{nullptr, xkb_state_unref};
    std::bitset<KEY_CNT> Pressed;
    std::bitset<KEY_CNT> Suppressed;
    std::optional<std::uint32_t> RepeatingKey;
    std::optional<window::detail::KeyboardClock::time_point> RepeatAt;
    std::int32_t RepeatRate{};
    std::chrono::milliseconds RepeatDelay{};
    bool Entered{};
    bool Focused{};
    bool Suspended{};
    bool Composing{};

    void CancelRepeat() noexcept;
    void LoseFocus() noexcept;
};
using PlatformKeyboardState = WaylandKeyboardState;
} // namespace pg::app::detail
