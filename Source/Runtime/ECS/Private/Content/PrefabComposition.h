#pragma once

#include <SceneContentTypes.h>

namespace pg::scene::detail
{
[[nodiscard]] Composition ComposePrefab(AssetId root, ContentSource& source, const FieldSchema& schema);
[[nodiscard]] std::expected<FieldRecipe, ContentIssueReason>
DecodeSceneField(FieldId field, const FieldDescription& description, const FieldValue& value);
} // namespace pg::scene::detail
