#pragma once

#include <SceneContentTypes.h>
#include <expected>
#include <string>
#include <string_view>

namespace pg::scene::detail
{
[[nodiscard]] std::expected<std::string, ContentIssue> EncodeSceneRecipe(const SceneRecipe& recipe);
[[nodiscard]] std::expected<SceneRecipe, ContentIssue> DecodeSceneRecipe(std::string_view bytes);
} // namespace pg::scene::detail
