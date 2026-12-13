#pragma once

#include <PanguECSExport.h>
#include <SceneContentTypes.h>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace pg::scene
{
[[nodiscard]] PG_ECS_API std::expected<SceneDocument, ContentIssue> DecodeDocument(std::string_view bytes);
[[nodiscard]] PG_ECS_API std::optional<AssetId> ParseAssetId(std::string_view text);
// 解码项目 Schema 并加入内置组件声明。
[[nodiscard]] PG_ECS_API std::expected<FieldSchema, ContentIssue> DecodeProjectSceneSchema(std::string_view bytes);
[[nodiscard]] PG_ECS_API std::expected<std::string, ContentIssue> EncodeDocument(const SceneDocument& document);
[[nodiscard]] PG_ECS_API Composition Compose(AssetId root, ContentSource& source, const FieldSchema& schema);
[[nodiscard]] PG_ECS_API std::expected<std::string, ContentIssue> EncodeRecipe(const SceneRecipe& recipe);
[[nodiscard]] PG_ECS_API std::expected<SceneRecipe, ContentIssue> DecodeRecipe(std::string_view bytes);
[[nodiscard]] PG_ECS_API std::string FormatContentIssue(const ContentIssue& issue, std::string_view documentPath = {},
                                                        std::string_view sourcePath = {});
} // namespace pg::scene
