#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <Window.h>
#include <string_view>

namespace pg::window::detail
{
[[nodiscard]] PG_WINDOW_API Result<DialogChoice> InterpretDialog(int exitCode, std::string_view output);
[[nodiscard]] PG_WINDOW_API Result<DialogChoice> RunDialog(const char* tool, std::string_view message, bool confirm);
} // namespace pg::window::detail
