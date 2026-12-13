#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace pg::build
{
struct SceneCookRequest
{
    std::filesystem::path Project;
    std::string Scene;
    std::filesystem::path Output;
    std::filesystem::path Depfile;
    std::filesystem::path DependencyTarget;
    std::filesystem::path PublishedRecipe;
};

[[nodiscard]] std::expected<void, std::string> CookScene(const SceneCookRequest& request);
[[nodiscard]] bool HasValidSceneRecipe(const std::filesystem::path& candidate);
} // namespace pg::build
