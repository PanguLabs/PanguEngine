#pragma once
#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

namespace pg::editor::test
{
inline void PrepareEditorProject(EditorAssetIndex& index, const std::filesystem::path& project,
                                 bool activateInput = false)
{
    const auto manifest = project / "Project.toml";
    const auto policy = project / "AssetStage.json";
    std::ofstream(manifest) << "[project]\nid='00000000000000000000000000000011'\n";
    std::ofstream(policy)
        << R"({"version":1,"mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
       "owners":[{"id":"game","domain":"Project"}],"initialMappings":[)"
        << (activateInput ? R"({"id":"00000000000000000000000000003000","priority":11})" : "")
        << R"(],"cook":{"roots":[]}})";
    const auto author = asset_tools::ReadAuthorProject(manifest, policy, "Windows");
    ASSERT_TRUE(author) << author.error().Reason;
    ASSERT_TRUE(index.RefreshAuthor(*author));
}
} // namespace pg::editor::test
