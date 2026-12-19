#pragma once

#include <InputMapping.h>
#include <charconv>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace pg::input::content
{
[[nodiscard]] inline std::optional<MappingId> ParseMappingId(std::string_view text)
{
    MappingId result;
    if (text.size() != result.Bytes.size() * 2)
    {
        return {};
    }
    for (auto& byte : result.Bytes)
    {
        const auto pair = text.substr(0, 2);
        const auto* end = std::to_address(pair.end());
        const auto parsed = std::from_chars(std::to_address(pair.begin()), end, byte, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
        {
            return {};
        }
        text.remove_prefix(2);
    }
    return result == MappingId{} ? std::nullopt : std::optional(result);
}

[[nodiscard]] inline std::string FormatMappingId(MappingId id)
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text;
    text.reserve(id.Bytes.size() * 2);
    for (const unsigned byte : id.Bytes)
    {
        text += kDigits.at(byte / 16U);
        text += kDigits.at(byte % 16U);
    }
    return text;
}
} // namespace pg::input::content
