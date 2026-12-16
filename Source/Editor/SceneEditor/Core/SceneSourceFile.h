#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace pg::editor::detail
{
[[nodiscard]] std::optional<std::string> ReadSceneSourceFile(const std::filesystem::path& path);
} // namespace pg::editor::detail
