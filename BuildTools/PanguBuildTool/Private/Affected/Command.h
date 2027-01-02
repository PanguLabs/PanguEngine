#pragma once

#include <expected>
#include <filesystem>
#include <iosfwd>
#include <nlohmann/json.hpp>
#include <span>
#include <string>

namespace pg::build::affected
{
struct Graph;
struct Rules;
[[nodiscard]] std::expected<nlohmann::json, std::string> ParseAffectedDocument(std::istream& input,
                                                                               const std::filesystem::path& path);
[[nodiscard]] std::expected<Graph, std::string> ReadGraph(const nlohmann::json& document,
                                                          const std::filesystem::path& manifest);
[[nodiscard]] std::expected<Rules, std::string> ParseRules(const nlohmann::json& document);
[[nodiscard]] std::expected<nlohmann::json, std::string> ReadAffectedDocument(const std::filesystem::path& path);
[[nodiscard]] int RunAffectedTests(std::span<const std::filesystem::path> args);
} // namespace pg::build::affected
