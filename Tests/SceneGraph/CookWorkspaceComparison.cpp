#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace scene;

constexpr AssetId kDock{.Low = 0x100};
constexpr AssetId kShip{.Low = 0x200};
constexpr AssetId kEngine{.Low = 0x300};
constexpr NodeId kDockNode{.Low = 0x101};
constexpr NodeId kEngineNode{.Low = 0x301};
constexpr PlacementId kPort{.Low = 0x110};
constexpr PlacementId kNested{.Low = 0x210};

void RegisterDocking(SceneWorkspace& workspace, const std::filesystem::path& engine)
{
    ASSERT_TRUE(workspace.Register(kDock, "Assets/Scenes/dock.scene.json"));
    ASSERT_TRUE(workspace.Register(kShip, "Assets/Prefabs/ship.prefab.json"));
    ASSERT_TRUE(workspace.Register(kEngine, engine));
}

TEST(SceneCookWorkspace, MatchesCookedInputsAndDiagnostics)
{
    SceneWorkspace workspace(BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(RegisterDocking(workspace, "Assets/Prefabs/engine.prefab.json"));
    const auto preview = workspace.Preview(kDock);
    ASSERT_TRUE(preview.Issues.empty());

    std::ifstream output("CookedRecipe.json", std::ios::binary);
    ASSERT_TRUE(output);
    const std::string bytes(std::istreambuf_iterator<char>{output}, std::istreambuf_iterator<char>{});
    const auto recipe = DecodeRecipe(bytes);
    ASSERT_TRUE(recipe);
    EXPECT_EQ(*recipe, preview.Recipe);
    const auto encoded = EncodeRecipe(preview.Recipe);
    ASSERT_TRUE(encoded);
    EXPECT_EQ(*encoded, bytes);

    // 编辑器和 CLI 读取同一次节点 ID 替换，保留两条独立诊断及各自的字段位置。
    SceneWorkspace conflict(BuiltinSceneSchema());
    ASSERT_NO_FATAL_FAILURE(RegisterDocking(conflict, "Assets/Prefabs/engine-conflict.prefab.json"));
    const auto invalid = conflict.Preview(kDock);
    std::ifstream diagnostics("CookDiagnostic.txt", std::ios::binary);
    ASSERT_TRUE(diagnostics);
    ASSERT_EQ(invalid.Issues.size(), 2U);
    std::string line;
    for (const auto& issue : invalid.Issues)
    {
        ASSERT_TRUE(std::getline(diagnostics, line));
        EXPECT_EQ(issue.Document, kDock);
        EXPECT_TRUE(line.contains("document=00000000000000000000000000000100"));
        EXPECT_TRUE(line.contains("field=00000000000000000000000000000002"));
        if (issue.Reason == ContentIssueReason::kUnresolvedReference)
        {
            EXPECT_TRUE(line.starts_with("UnresolvedReference"));
            EXPECT_TRUE(line.contains("node=00000000000000000000000000000101"));
            EXPECT_EQ(issue.Node, kDockNode);
            EXPECT_EQ(issue.Field, kSceneRequiredReferenceField);
            EXPECT_TRUE(issue.Placements.empty());
        }
        else
        {
            EXPECT_EQ(issue.Reason, ContentIssueReason::kMissingOverrideTarget);
            EXPECT_TRUE(line.starts_with("MissingOverrideTarget"));
            EXPECT_TRUE(line.contains("node=00000000000000000000000000000301"));
            EXPECT_TRUE(line.contains("placements=/00000000000000000000000000000110/"
                                      "00000000000000000000000000000210/"));
            EXPECT_EQ(issue.Node, kEngineNode);
            EXPECT_EQ(issue.Field, kSceneMaterialField);
            EXPECT_EQ(issue.Placements, (std::vector{kPort, kNested}));
        }
    }
    EXPECT_FALSE(std::getline(diagnostics, line));
}
} // namespace
} // namespace pg::editor
