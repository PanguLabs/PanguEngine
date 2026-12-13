#pragma once

#include <SceneContentTypes.h>
#include <expected>
#include <string>
#include <string_view>

namespace pg::scene::detail
{
[[nodiscard]] std::expected<SceneDocument, ContentIssue> DecodeSceneDocument(std::string_view bytes);
[[nodiscard]] std::expected<FieldSchema, ContentIssue> DecodeSceneSchema(std::string_view bytes);
[[nodiscard]] std::expected<std::string, ContentIssue> EncodeSceneDocument(const SceneDocument& document);
} // namespace pg::scene::detail
