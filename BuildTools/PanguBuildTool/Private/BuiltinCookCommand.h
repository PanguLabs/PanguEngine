#pragma once

#include <span>
#include <string_view>

namespace pg::build
{
int RunBuiltinCook(std::span<const std::string_view> args);
} // namespace pg::build
