#pragma once

#include <SceneContentTypes.h>
#include <expected>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <string_view>

namespace pg::scene::detail
{
[[nodiscard]] std::expected<SceneDocument, ContentIssue> DecodeSceneDocument(std::string_view bytes);
[[nodiscard]] std::expected<SceneDocument, ContentIssue> DecodeSceneSourceV2(const nlohmann::json& document);
[[nodiscard]] std::expected<SceneDocument, ContentIssue> DecodeSceneDocumentValue(const nlohmann::json& document);
[[nodiscard]] nlohmann::json EncodeSceneDocumentValue(const SceneDocument& document);
[[nodiscard]] std::expected<FieldSchema, ContentIssue> DecodeSceneSchema(std::string_view bytes);
[[nodiscard]] std::expected<std::string, ContentIssue> EncodeSceneDocument(const SceneDocument& document);
} // namespace pg::scene::detail
