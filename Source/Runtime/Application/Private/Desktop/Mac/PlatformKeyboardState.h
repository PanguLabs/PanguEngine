#pragma once

#include <bitset>

namespace pg::app::detail
{
struct PlatformKeyboardState
{
    std::bitset<256> Held;
};
} // namespace pg::app::detail
