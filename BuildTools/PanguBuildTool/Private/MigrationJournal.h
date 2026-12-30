#pragma once

#include "AssetMigration.h"
#include <filesystem>
#include <functional>
#include <string_view>

namespace pg::build
{
[[nodiscard]] ToolResult<void> ApplyMigration(const std::filesystem::path& planFile,
                                              const std::filesystem::path& copyRoot,
                                              const std::filesystem::path& request);
[[nodiscard]] ToolResult<void> RecoverMigration(const std::filesystem::path& planFile,
                                                const std::filesystem::path& copyRoot);
namespace migration
{
inline constexpr std::string_view kPending = ".pangu-migration";
[[nodiscard]] bool Pending(const std::filesystem::path& projectRoot);
using Progress = std::function<void(std::string_view)>;
[[nodiscard]] ToolResult<void> Apply(const std::filesystem::path& planFile, const std::filesystem::path& copyRoot,
                                     const std::filesystem::path& request, const Progress& progress);
} // namespace migration
} // namespace pg::build
