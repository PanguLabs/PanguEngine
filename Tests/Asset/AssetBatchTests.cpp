#include "AssetFixture.h"
#include "Fixtures/LoaderProvider.h"
#include "RequestFixture.h"
#include <AssetError.h>
#include <AssetLoadHandle.h>
#include <AssetRef.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <ScopeTestSupport.h>
#include <TaskError.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <vector>

namespace pg::asset::test
{
namespace
{
using AssetBatch = RequestFixture;
TEST_F(AssetBatch, OrderAndPartial)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    std::array specs{
        LoadSpec{.Id = Main, .Kind = "Sample", .Origin = "left"},
        LoadSpec{.Id = Three, .Kind = "Wrong", .Origin = "broken"},
        LoadSpec{.Id = Main, .Kind = "Sample", .Origin = "right"},
    };
    unsigned allCallbacks{};
    unsigned batchCallbacks{};
    auto all = Manager->LoadBatch(specs, {.Client = Client, .Completion = [&] noexcept { ++allCallbacks; }});
    auto partial = Manager->LoadBatch(specs, BatchPolicy::kAllowPartial,
                                      {.Client = Client, .Completion = [&] noexcept { ++batchCallbacks; }});
    specs = {};
    auto independent = AssetRef<Sample>(Main).LoadAsync(*Manager, {.Client = Client});
    ASSERT_TRUE(all && partial && independent && Manager->Pump(1));
    EXPECT_FALSE(all->IsComplete());
    EXPECT_EQ(allCallbacks, 0U);
    EXPECT_EQ(partial->InspectItem(1)->Failure, MakeAssetError(AssetError::kTypeMismatch));
    ASSERT_TRUE(Wait(*all) && Wait(*partial) && Wait(*independent));
    ASSERT_TRUE(Manager->Pump(16));
    EXPECT_EQ(allCallbacks, 1U);
    EXPECT_EQ(batchCallbacks, 1U);
    EXPECT_EQ(all->InspectItem(0)->Stage, LoadStage::kReady);
    EXPECT_EQ(all->InspectItem(1)->Requested.Origin, "broken");
    EXPECT_EQ(partial->InspectItem(0)->Requested.Origin, "left");
    EXPECT_EQ(partial->InspectItem(2)->Requested.Origin, "right");
    EXPECT_EQ(partial->InspectItem(0)->Attempt, partial->InspectItem(2)->Attempt);
    EXPECT_FALSE(partial->InspectItem(3));
    unsigned allDelivered{};
    unsigned partialDelivered{};
    for (std::size_t index = 0; index < 3; ++index)
    {
        allDelivered += static_cast<unsigned>(all->Get<Sample>(index).has_value());
        partialDelivered += static_cast<unsigned>(partial->Get<Sample>(index).has_value());
    }
    EXPECT_EQ(allDelivered, 0U);
    EXPECT_EQ(partialDelivered, 2U);
    const auto first = partial->Get<Sample>(2);
    const auto second = partial->Get<Sample>(2);
    ASSERT_TRUE(first && second);
    partial->Release();
    EXPECT_EQ(Manager->Inspect().Requests, 1U);
    EXPECT_EQ(Manager->Inspect().External, 2U);
    EXPECT_TRUE(independent->Get<Sample>());
    EXPECT_EQ(Files.Pack->Reads.at("CompiledAssets/Products/main"), 1U);
    EXPECT_EQ(pg::test::Observer().Count(pg::test::Event::kDecodeAllocate), 2U);
}

TEST_F(AssetBatch, EmptyAndCancelAll)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    EXPECT_EQ(Manager->LoadBatch({}, {.Client = Client}),
              std::unexpected(task::MakeTaskError(task::TaskError::kInvalidDescription)));
    const std::array specs{LoadSpec{.Id = Main, .Kind = "Sample"}, LoadSpec{.Id = One, .Kind = "Sample"}};
    unsigned callbacks{};
    auto group = Manager->LoadBatch(specs, {.Client = Client, .Completion = [&] noexcept { ++callbacks; }});
    ASSERT_TRUE(group && Manager->Pump(0) && group->Cancel());
    ASSERT_TRUE(Wait(*group) && Until([&] { return Manager->Inspect().ReservedBytes == 0; }));
    EXPECT_EQ(callbacks, 1U);
    EXPECT_EQ(group->InspectItem(0)->Stage, LoadStage::kCancelled);
    EXPECT_EQ(group->InspectItem(1)->Stage, LoadStage::kCancelled);
    EXPECT_EQ(Manager->Inspect().Requests, 0U);
    EXPECT_EQ(Manager->Inspect().Loading, 0U);
}

TEST_F(AssetBatch, CancelAfterHit)
{
    ASSERT_NO_FATAL_FAILURE(StartRequests());
    const auto held = AssetRef<Sample>(Three).LoadSynchronous(*Manager);
    ASSERT_TRUE(held);
    const std::array specs{LoadSpec{.Id = Three, .Kind = "Sample"}, LoadSpec{.Id = Main, .Kind = "Sample"}};
    auto group = Manager->LoadBatch(specs, BatchPolicy::kAllowPartial, {.Client = Client});
    ASSERT_TRUE(group && Manager->Pump(0));
    EXPECT_EQ(group->InspectItem(0)->Stage, LoadStage::kReady);
    EXPECT_EQ(group->Get<Sample>(0), std::unexpected(MakeAssetError(AssetError::kBusy)));
    ASSERT_TRUE(group->Cancel() && Wait(*group));
    EXPECT_EQ(group->Get<Sample>(0), std::unexpected(MakeAssetError(AssetError::kCancelled)));
    EXPECT_EQ(Manager->Inspect().Requests, 0U);
    EXPECT_TRUE(held->Borrow());
    unsigned callbacks{};
    auto fresh = Manager->LoadBatch(specs, {.Client = Client, .Completion = [&] noexcept { ++callbacks; }});
    ASSERT_TRUE(fresh && AssetRef<Sample>(Main).LoadSynchronous(*Manager));
    EXPECT_FALSE(fresh->IsComplete());
    EXPECT_EQ(fresh->InspectItem(0)->Stage, LoadStage::kQueued);
    EXPECT_EQ(fresh->InspectItem(1)->Stage, LoadStage::kReady);
    EXPECT_EQ(callbacks, 0U);
    EXPECT_EQ(Manager->Pump(1), 1U);
    EXPECT_TRUE(fresh->Get<Sample>(0) && fresh->Get<Sample>(1));
    EXPECT_EQ(callbacks, 1U);
}

TEST_F(AssetBatch, BoundedReadsAndResubmit)
{
    // 由同一段包内容投影不同的产品身份，首轮 256 个 IO 槽均未交付。
    ASSERT_NO_FATAL_FAILURE(StartRequests(
        [](auto& view)
        {
            const deployment::ProductKey seed{.Asset = kMainKey.Asset, .SubId = 3};
            const auto block = view.Index.Blocks.at({.Owner = seed, .Kind = deployment::BlockKind::kMain});
            for (std::uint32_t id = 4; id <= 260; ++id)
            {
                const deployment::ProductKey key{.Asset = kMainKey.Asset, .SubId = id};
                auto product = view.Index.Products.at(seed);
                product.Product.Id = key;
                view.Index.Products.emplace(key, product);
                view.Index.Blocks.emplace(deployment::BlockKey{.Owner = key, .Kind = deployment::BlockKind::kMain},
                                          block);
            }
        },
        65536));
    std::vector<LoadSpec> specs;
    for (std::uint32_t id = 4; id <= 260; ++id)
    {
        specs.push_back({.Id = {.Asset = Main.Asset, .SubId = id}, .Kind = "Sample"});
    }
    auto group = Manager->LoadBatch(specs, BatchPolicy::kAllowPartial, {.Client = Client});
    ASSERT_TRUE(group && Manager->Pump(0));
    EXPECT_EQ(group->InspectItem(256)->Failure, MakeAssetError(AssetError::kCapacityExhausted));
    EXPECT_EQ(Manager->Inspect().InFlight, 256U);
    EXPECT_EQ(AssetRef<Sample>(One).LoadSynchronous(*Manager),
              std::unexpected(MakeAssetError(AssetError::kCapacityExhausted)));
    EXPECT_EQ(Manager->Inspect().InFlight, 256U);
    ASSERT_TRUE(group->Cancel() && Wait(*group));
    ASSERT_TRUE(Until([&] { return Manager->Inspect().ReservedBytes == 0; }));
    EXPECT_EQ(Manager->Inspect().Loading, 0U);
    EXPECT_EQ(Manager->Inspect().Requests, 0U);
    EXPECT_TRUE(AssetRef<Sample>(specs.back().Id).LoadSynchronous(*Manager));
    EXPECT_TRUE(AssetRef<Sample>(One).LoadSynchronous(*Manager));
}
} // namespace
} // namespace pg::asset::test
