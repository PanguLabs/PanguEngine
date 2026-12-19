#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace pg::build::cook
{
struct RecipeOutput
{
    std::filesystem::path Manifest;
    std::filesystem::path Output;
    std::filesystem::path Depfile;
    std::filesystem::path DependencyTarget;
    std::filesystem::path PublishedRecipe;
    std::filesystem::path ManifestDependency{};
};

[[nodiscard]] std::expected<std::string, std::string> ReadBoundedFile(const std::filesystem::path& path,
                                                                      std::size_t limit);
[[nodiscard]] std::expected<void, std::string> PublishFile(const std::filesystem::path& output, std::string_view bytes,
                                                           std::span<const std::filesystem::path> inputs);
[[nodiscard]] std::expected<void, std::string>
PublishRecipe(const RecipeOutput& request, const std::set<std::filesystem::path>& inputs, std::string_view encoded,
              std::span<const std::filesystem::path> registeredSources = {});
} // namespace pg::build::cook
