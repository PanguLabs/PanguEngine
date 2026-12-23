#pragma once

#include "ProjectArguments.h"
#include <Result.h>
#include <WindowTypes.h>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace pg::project
{
struct ProjectSelection;
using GameArgument = std::basic_string_view<std::filesystem::path::value_type>;
[[nodiscard]] Result<GameArguments> ParseGameArguments(std::span<const GameArgument> args, std::string& error);
[[nodiscard]] Result<window::Settings> ResolveWindow(const window::Settings& project, const GameArguments& args,
                                                     bool supportsBorderless, std::string& warning);
[[nodiscard]] Status ReadDesktopSettings(std::string_view json, ProjectSelection& out, std::string& error);
} // namespace pg::project
