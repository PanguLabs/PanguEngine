#pragma once

#include <AssetIdentity.h>
#include <SceneContentTypes.h>
#include <vector>

namespace pg::editor
{
class EditorAssetIndex;
class SceneWorkspace;
[[nodiscard]] asset_tools::ProductId AuthorProduct(const scene::ResourceProduct& product) noexcept;
[[nodiscard]] scene::Composition ComposeAuthorScene(SceneWorkspace& workspace, scene::AssetId root,
                                                    const EditorAssetIndex& index);
[[nodiscard]] std::vector<asset_tools::ProductId> PreviewRoots(const scene::Composition* scene);
} // namespace pg::editor
