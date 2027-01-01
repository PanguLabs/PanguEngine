#pragma once

#include "../../StageRecipe.h"

#include <AssetIdentity.h>
#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <cstddef>
#include <filesystem>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::scene::test
{
inline void RegisterDocking(editor::SceneWorkspace& workspace, editor::EditorAssetIndex& index,
                            const std::filesystem::path& engine = "Assets/Prefabs/engine.prefab")
{
    std::error_code error;
    const auto root = std::filesystem::current_path(error);
    ASSERT_FALSE(error);
    const auto project = asset_tools::ReadAuthorProject(root / "Project.toml", root / "AssetStage.json", "Windows");
    ASSERT_TRUE(project);
    ASSERT_TRUE(index.RefreshAuthor(*project));
    workspace.BindAuthorIndex(index);
    ASSERT_TRUE(workspace.Register({.Low = 0x100}, root / "Assets/Scenes/dock.scene", DocumentKind::kScene));
    ASSERT_TRUE(workspace.Register({.Low = 0x200}, root / "Assets/Prefabs/ship.prefab", DocumentKind::kPrefab));
    ASSERT_TRUE(workspace.Register({.Low = 0x300}, root / engine, DocumentKind::kPrefab));
}

inline void ReadDockingRecipe(std::string_view bytes, SceneRecipe& recipe) { ReadStageRecipe(bytes, recipe, 4); }
} // namespace pg::scene::test
