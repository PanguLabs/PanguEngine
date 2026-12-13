#pragma once

#include <SceneContentTypes.h>

namespace pg::scene::detail
{
[[nodiscard]] Composition ComposePrefab(AssetId root, ContentSource& source, const FieldSchema& schema);
} // namespace pg::scene::detail
