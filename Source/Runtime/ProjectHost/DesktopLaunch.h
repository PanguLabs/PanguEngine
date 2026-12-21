#pragma once

#include "ProjectArguments.h"
#include <Result.h>
#include <WindowTypes.h>
#include <span>
#include <string>
#include <string_view>

namespace pg::project
{
struct ProjectSelection;
[[nodiscard]] Result<GameArguments> ParseGameArguments(std::span<const std::wstring_view> args, std::string& error);
[[nodiscard]] Result<window::Settings> ResolveWindow(const window::Settings& project, const GameArguments& args,
                                                     bool supportsBorderless, std::string& warning);
[[nodiscard]] Status ReadDesktopSettings(std::string_view json, ProjectSelection& out, std::string& error);
} // namespace pg::project
