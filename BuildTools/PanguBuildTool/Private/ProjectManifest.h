#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace pg::build::project
{
[[nodiscard]] std::expected<std::string, std::string>
DiscoverProjectsJson(const std::filesystem::path& engineRoot,
                     const std::optional<std::filesystem::path>& projectSelection);
} // namespace pg::build::project
