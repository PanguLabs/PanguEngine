#include "AssetRegistryFixture.h"
#include "AssetRegistryView.h"
#include "AssetWorkspace.h"
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <algorithm>
#include <gtest/gtest.h>

namespace pg::asset_tools::test
{
namespace
{
class AssetRegistryParity : public AssetWorkspace
{
};

TEST_F(AssetRegistryParity, DiskView)
{
    const auto root = WorkspaceRoot() / "Assets";
    const auto cache = WorkspaceRoot() / "Build" / "AssetDatabase";
    const RegistryFixtureInputs inputs(root);
    const auto request = inputs.Request({.Directory = cache, .Access = AssetCacheAccess::kBuildToolWrite});
    editor::AssetRegistryView view;
    ASSERT_NO_FATAL_FAILURE(
        ExerciseRegistryFixture(root,
                                [&](RegistryFixtureState state)
                                {
                                    AssetTree before;
                                    AssetTree after;
                                    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), before));
                                    const auto result = view.Refresh(request);
                                    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(WorkspaceRoot(), after));
                                    EXPECT_EQ(before, after);
                                    EXPECT_EQ(result.Cache.Read, AssetCacheRead::kMissing);
                                    EXPECT_EQ(result.Cache.Write, AssetCacheWrite::kReadOnly);
                                    EXPECT_TRUE(result.Cache.HitKeys.empty());
                                    ASSERT_NO_FATAL_FAILURE(ExpectRegistryView(result, state));
                                }));

    auto unconfigured = request;
    unconfigured.Analysis.Domains = nullptr;
    const auto result = view.Refresh(unconfigured);
    EXPECT_TRUE(std::ranges::any_of(result.GlobalIssues,
                                    [](const AssetIssue& issue)
                                    {
                                        return issue.Category == AssetIssueCategory::kInvalidDomain &&
                                               issue.Key == "/Game" && issue.Location == "/owner";
                                    }));
}
} // namespace
} // namespace pg::asset_tools::test
