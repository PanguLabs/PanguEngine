#pragma once

#include "AssetMigration.h"
#include <array>
#include <filesystem>
#include <map>
#include <string>

namespace pg::build
{
struct StageReceipt;
namespace migration
{
inline constexpr std::array kLegacyRegistrations{
    "meshes", "baseColorTextures", "scenes", "prefabs", "materials", "inputMappings",
};
using Files = std::map<std::string, std::string>;
struct Snapshot
{
    std::filesystem::path Root;
    Files Inputs;
};
[[nodiscard]] ToolResult<Snapshot> ReadInputs(const MigrationPlan& plan, const std::filesystem::path& stagingRoot);
[[nodiscard]] ToolResult<void> Convert(const MigrationPlan& plan, Files& files);
[[nodiscard]] ToolResult<StageReceipt> ValidateBundle(const std::filesystem::path& stagingRoot,
                                                      const std::filesystem::path& request);
[[nodiscard]] std::string GenerateId();
} // namespace migration

[[nodiscard]] ToolResult<void> StageMigration(const MigrationPlan& plan, const std::filesystem::path& stagingRoot);
[[nodiscard]] ToolResult<void> ValidateMigration(const std::filesystem::path& stagingRoot,
                                                 const std::filesystem::path& request);
} // namespace pg::build
