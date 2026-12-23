#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pg::app::detail
{
struct Win32KeyboardState
{
    std::bitset<512> ImeKeys;
    std::wstring Preedit;
    std::vector<std::uint8_t> Attributes;
    std::size_t Cursor{};
    struct SurrogateRun
    {
        wchar_t Unit{};
        std::uint16_t Count{};
    };
    SurrogateRun PendingHigh;
    bool Composing{};
};
} // namespace pg::app::detail
