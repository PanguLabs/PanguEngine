#pragma once

#include <WindowTypes.h>
#include <expected>
#include <string>
#include <toml++/toml.h> // IWYU pragma: keep

namespace pg::build::project
{
// toml++ 通过聚合头公开 table。
[[nodiscard]] std::expected<window::Settings, std::string> ParseWindowSettings(const toml::table& root);
} // namespace pg::build::project
