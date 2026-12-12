#pragma once

#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace pg::build::project
{
class AssetDirectorySpellings
{
public:
    [[nodiscard]] std::expected<void, std::string> AddParents(const std::filesystem::path& output);

private:
    std::map<std::u32string, std::string> Spellings;
};

[[nodiscard]] std::expected<std::string, std::string>
DiscoverProjectsJson(const std::filesystem::path& engineRoot,
                     const std::optional<std::filesystem::path>& projectSelection);
} // namespace pg::build::project
