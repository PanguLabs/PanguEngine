#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pg::build::project
{
[[nodiscard]] std::expected<std::string, std::string>
DiscoverProjectsJson(const std::filesystem::path& engineRoot,
                     const std::optional<std::filesystem::path>& projectSelection, bool assetStage = false,
                     const std::filesystem::path& explicitPolicy = {}, std::string_view target = {});
} // namespace pg::build::project
