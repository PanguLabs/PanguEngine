#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build
{
template <typename T>
using ToolResult = std::expected<T, std::string>;

struct MigrationField
{
    std::string Document;
    std::string Pointer;
    std::string Source;
    std::string Target;
};

struct MigrationCallSite
{
    std::string File;
    std::size_t Offset{};
    std::string Value;
};

struct MigrationPlan
{
    // Project 仅指本轮读取的清单。Inputs 和调用点相对项目根，其余路径相对 Assets。
    std::filesystem::path Project;
    std::string Name;
    std::string Schema;
    std::map<std::string, std::string> Inputs;
    std::string Fingerprint;
    std::set<std::string> Registered;
    std::set<std::string> Unregistered;
    std::set<std::string> UnusedRegistered;
    std::set<std::string> Meshes;
    std::set<std::string> Textures;
    std::map<std::string, std::string> Documents;
    std::map<std::string, std::string> Materials;
    std::map<std::string, std::string> ExtraReasons;
    std::map<std::string, std::set<std::string>> Buffers;
    std::vector<MigrationField> Fields;
    std::vector<MigrationCallSite> CallSites;
    std::vector<std::string> Conflicts;
    // 以目标作者文件为键，外部资产用源文件路径，项目用 Project.toml。仅导出或载入后 Ids 完整。
    std::map<std::string, std::string> OldIds;
    std::map<std::string, std::string> Ids;
};

[[nodiscard]] ToolResult<MigrationPlan> InspectMigration(const std::filesystem::path& project);
[[nodiscard]] ToolResult<void> ExportMigration(const MigrationPlan& plan, const std::filesystem::path& buildRoot);
[[nodiscard]] ToolResult<MigrationPlan> LoadMigration(const std::filesystem::path& project,
                                                      const std::filesystem::path& planFile);
int RunAssetMigration(std::span<const std::string_view> args);
} // namespace pg::build
