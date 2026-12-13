#pragma once

#include <nlohmann/json.hpp>
#include <string_view>

namespace pg::scene::detail
{
[[nodiscard]] inline bool IsValidUtf8(std::string_view text)
{
    using Json = nlohmann::json;
    const Json original(text);
    const auto sanitized = original.dump(-1, ' ', false, Json::error_handler_t::replace);
    return Json::parse(sanitized, nullptr, false) == original;
}
} // namespace pg::scene::detail
