#pragma once

#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <filesystem>
#include <gtest/gtest.h>

namespace pg::scene::test
{
inline void RegisterOriginDoor(editor::SceneWorkspace& workspace, editor::EditorAssetIndex& index,
                               const std::filesystem::path& assets)
{
    const auto root = assets.parent_path();
    const auto project = asset_tools::ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Windows");
    ASSERT_TRUE(project);
    ASSERT_TRUE(index.RefreshAuthor(*project));
    workspace.BindAuthorIndex(index);
    ASSERT_TRUE(workspace.Register({.Low = 0x1000}, assets / "Scenes/origin.scene", DocumentKind::kScene));
    ASSERT_TRUE(workspace.Register({.Low = 0x2000}, assets / "Prefabs/panel.prefab", DocumentKind::kPrefab));
}
} // namespace pg::scene::test
