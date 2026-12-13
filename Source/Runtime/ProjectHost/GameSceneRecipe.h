#pragma once

#include <EcsError.h>
#include <Result.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <map>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>

namespace pg::project
{
[[nodiscard]] inline auto SceneRecipeError() noexcept
{
    return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
}

[[nodiscard]] inline Result<std::string> ReadGameSceneFile(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary};
    input.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(input.tellg());
    if (size <= 0 || std::cmp_greater(size, scene::kMaxSceneRecipeBytes))
    {
        return SceneRecipeError();
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
    {
        return SceneRecipeError();
    }
    return bytes;
}

[[nodiscard]] inline Result<std::optional<scene::SceneRecipe>>
ReadGameSceneRecipe(const std::map<std::string, std::string>& files, std::string_view key, const auto& read)
{
    const auto member = files.find(std::string{key});
    if (member == files.end() || !member->second.ends_with(".recipe"))
    {
        return std::nullopt;
    }
    const auto bytes = read(member->second);
    if (!bytes)
    {
        std::println(stderr, "Game scene {}: cannot read {}", key, member->second);
        return std::unexpected(bytes.error());
    }
    auto recipe = scene::DecodeRecipe(*bytes);
    if (!recipe)
    {
        std::println(stderr, "Game scene {}: invalid recipe {} (reason={})", key, member->second,
                     std::to_underlying(recipe.error().Reason));
        return SceneRecipeError();
    }
    return std::move(*recipe);
}
} // namespace pg::project
