#include "StageFixture.h"

#include "BuiltinBuilder.h"
#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"

#include <AssetCookSession.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>

namespace pg::build::test
{
namespace
{
using StageCook = StageFixture;

TEST_F(StageCook, SameSnapshot)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    const auto request = StageRequest(workspace);
    unsigned accepts{};
    const auto cooked =
        CookForStage(request,
                     [&](const StageView& view) -> ddc::Result<void>
                     {
                         ++accepts;
                         EXPECT_TRUE(view.Session.Revalidate(view.Plan, view.PolicyInputs));
                         EXPECT_TRUE(view.Candidate.Verify());
                         EXPECT_EQ(view.Products.size(), view.Plan.Products.size());
                         const auto scene = std::ranges::find(view.Products, kWorld, &BoundProduct::Id);
                         EXPECT_NE(scene, view.Products.end());
                         if (scene != view.Products.end())
                         {
                             const auto& product = *scene;
                             EXPECT_EQ(product.Snapshot, view.Plan.Snapshot);
                             EXPECT_EQ(product.Format, "scene-recipe");
                             EXPECT_EQ(product.Version, 1U);
                         }
                         EXPECT_TRUE(fs::equivalent(view.Candidate.Directory().parent_path(), request.ScratchRoot));
                         EXPECT_TRUE(fs::equivalent(view.Candidate.InputManifest().parent_path().parent_path(),
                                                    request.ScratchRoot / "InputManifests"));

                         const auto databaseBusy = BeginCook(request.Scan, request.Destination);
                         EXPECT_FALSE(databaseBusy);
                         if (!databaseBusy)
                         {
                             EXPECT_EQ(databaseBusy.error().Location, "writer.lock");
                         }
                         auto otherScan = request.Scan;
                         otherScan.Cache.Directory = workspace.Work() / "OtherDatabase";
                         const auto destinationBusy = BeginCook(otherScan, request.Destination / ".");
                         EXPECT_FALSE(destinationBusy);
                         if (!destinationBusy)
                         {
                             EXPECT_EQ(destinationBusy.error().Location, ".pangu-cook.lock");
                         }
                         return {};
                     });
    ASSERT_TRUE(cooked) << Explain(cooked.error());
    EXPECT_EQ(accepts, 1U);
}

TEST_F(StageCook, RejectAndRetry)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = StageRequest(workspace);
    request.RetainCandidate = true;
    fs::path rejectedDirectory;
    const auto rejected = CookForStage(
        request,
        [&](const StageView& view) -> ddc::Result<void>
        {
            rejectedDirectory = view.Candidate.Directory();
            EXPECT_TRUE(fs::is_directory(rejectedDirectory));
            return std::unexpected(ddc::Error{.Stage = ddc::ErrorStage::kValidate, .Reason = "拒收 Stage 候选"});
        });
    EXPECT_FALSE(rejected);
    ASSERT_FALSE(rejectedDirectory.empty());
    EXPECT_FALSE(fs::exists(rejectedDirectory));

    unsigned retryAccepts{};
    fs::path retryDirectory;
    const auto retried = CookForStage(request,
                                      [&](const StageView& view) -> ddc::Result<void>
                                      {
                                          ++retryAccepts;
                                          retryDirectory = view.Candidate.Directory();
                                          return view.Candidate.Verify();
                                      });
    ASSERT_TRUE(retried) << Explain(retried.error());
    EXPECT_EQ(retryAccepts, 1U);
    ASSERT_FALSE(retryDirectory.empty());
    EXPECT_FALSE(fs::exists(retryDirectory));
    for (const auto& entry : fs::directory_iterator(request.Destination))
    {
        EXPECT_EQ(entry.path().filename(), ".pangu-cook.lock");
    }
}

TEST_F(StageCook, RejectsOverlappingOrMissingScratch)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = StageRequest(workspace);
    const StageSink accept = [](const StageView&) -> ddc::Result<void>
    {
        ADD_FAILURE() << "无效暂存根进入了接收回调";
        return {};
    };
    for (const auto& scratch : {
             fs::path{},
             request.BuildRoot,
             workspace.Work() / "OtherStage",
             request.Destination / "Stage",
             workspace.Assets() / "Stage",
             request.BuildRoot / "DerivedDataCache/Stage",
             request.Scan.Cache.Directory / "Stage",
         })
    {
        request.ScratchRoot = scratch;
        EXPECT_FALSE(CookForStage(request, accept)) << scratch;
        EXPECT_FALSE(fs::exists(request.Destination));
    }
}
} // namespace
} // namespace pg::build::test
