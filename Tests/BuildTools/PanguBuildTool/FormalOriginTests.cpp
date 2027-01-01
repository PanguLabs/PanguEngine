#include "StageFixture.h"

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace pg::build::test
{
namespace
{
using FormalOrigin = StageFixture;

TEST_F(FormalOrigin, IdentityAndClosure)
{
    const fs::path project{PANGU_FORMAL_ORIGIN};
    const auto author = ReadAuthorProject(project / "Project.toml", project / "AssetStage.json", "Windows");
    ASSERT_TRUE(author) << author.error().Key << " " << author.error().Reason;
    const auto selection = author->Selection();
    std::map<std::string, AssetId> identities;
    std::map<ProductId, std::vector<PlannedReference>> dependencies;
    // 每轮重开 Registry，隔离数据库依次冷写、热读、清空后重建。
    for (unsigned pass = 0; pass < 3; ++pass)
    {
        SCOPED_TRACE(pass);
        auto request = author->Scan();
        request.Cache = {.Directory = TestRoot() / "Database", .Access = AssetCacheAccess::kBuildToolWrite};
        if (pass == 2)
        {
            std::error_code error;
            ASSERT_GT(fs::remove_all(request.Cache.Directory, error), 0U);
            ASSERT_FALSE(error);
        }
        AssetRegistry registry;
        const auto scan = registry.Refresh(request);
        ASSERT_TRUE(scan.Snapshot);
        const auto plan = PlanCook(scan, selection);
        ASSERT_TRUE(plan) << plan.error().Issue.Key << " " << plan.error().Issue.Reason;
        std::map<std::string, AssetId> sources;
        for (const auto* source : scan.Snapshot->FindSources())
        {
            ASSERT_EQ(source->Status, AssetStatus::kValid) << source->Analysis.Key;
            sources.emplace(source->Analysis.Key, source->Analysis.Id);
        }
        std::map<ProductId, std::vector<PlannedReference>> products;
        for (const auto& product : plan->Products)
        {
            if (product.Owner.Domain == AssetDomain::kProject)
            {
                EXPECT_EQ(product.Id.SubId, 0U);
                ASSERT_TRUE(products.emplace(product.Id, product.References).second);
            }
        }
        const auto projectProducts = products.size();
        EXPECT_EQ(projectProducts, 8U);
        if (pass == 0)
        {
            identities = sources;
            dependencies = products;
        }
        EXPECT_EQ(sources, identities);
        EXPECT_EQ(products, dependencies);

        const auto id = [&](const char* key)
        {
            const auto it = sources.find(key);
            EXPECT_NE(it, sources.end()) << key;
            return it == sources.end() ? AssetId{} : it->second;
        };
        const auto sceneId = id("/Game/scenes/origin.scene");
        const auto prefabId = id("/Game/prefabs/panel.prefab");
        const auto inputId = id("/Game/input/gameplay.input");
        EXPECT_EQ(sceneId.Low, 0x1000U);
        EXPECT_EQ(prefabId.Low, 0x2000U);
        EXPECT_EQ(inputId.Low, 0x3000U);
        EXPECT_EQ(sceneId.High | prefabId.High | inputId.High, 0U);
        ASSERT_EQ(plan->InitialMappings.size(), 1U);
        const auto priority = plan->InitialMappings.front().Priority;
        EXPECT_EQ(priority, 0);
        EXPECT_EQ(plan->InitialMappings.front().Id, ProductId{.Asset = inputId});

        const ProductId sceneProduct{.Asset = sceneId};
        const ProductId right{.Asset = id("/Game/meshes/right-panel.gltf")};
        ASSERT_EQ(selection.Roots.size(), 2U);
        EXPECT_TRUE(std::ranges::contains(selection.Roots, right));
        EXPECT_TRUE(std::ranges::contains(selection.Roots, sceneProduct));
        EXPECT_TRUE(products.contains(right));
        EXPECT_TRUE(products.contains(ProductId{.Asset = inputId}));
        const auto* source = scan.Snapshot->FindSourceAt("/Game/scenes/origin.scene");
        ASSERT_NE(source, nullptr);
        if (!source->Analysis.Scene)
        {
            FAIL() << "缺少正式场景的作者文档";
        }
        const auto& document = *source->Analysis.Scene;
        ASSERT_EQ(document.Placements.size(), 2U);
        for (const auto& placement : document.Placements)
        {
            EXPECT_EQ(placement.Asset, prefabId);
            EXPECT_EQ(placement.Kind, scene::PlacementKind::kPrefab);
        }
        constexpr scene::PlacementId kLeft{.Low = 0x1010};
        constexpr scene::PlacementId kDoor{.Low = 0x1020};
        ASSERT_EQ(document.Overrides.size(), 1U);
        EXPECT_EQ(document.Overrides.front().TopPlacement, kDoor);
        EXPECT_EQ(document.Overrides.front().Key.Object.Node.Low, 0x2001U);
        EXPECT_EQ(document.Overrides.front().Key.Field.Low, 2U);

        const ProductId wall{.Asset = id("/Game/meshes/wall.gltf")};
        const ProductId brick{.Asset = id("/Game/materials/brick.material")};
        const ProductId tile{.Asset = id("/Game/materials/tile.material")};
        ASSERT_TRUE(products.contains(sceneProduct));
        const auto& references = products.at(sceneProduct);
        ASSERT_EQ(references.size(), 4U);
        const auto checkPlacement = [&](scene::PlacementId placement, ProductId target)
        {
            EXPECT_EQ(std::ranges::count_if(references,
                                            [&](const PlannedReference& ref)
                                            {
                                                const auto& path = ref.Edge.Location.Field.Object.Placements;
                                                return ref.Edge.To == GraphNode{target} && path.size() == 1 &&
                                                       path.front() == placement;
                                            }),
                      1);
        };
        checkPlacement(kLeft, wall);
        checkPlacement(kDoor, wall);
        checkPlacement(kLeft, brick);
        checkPlacement(kDoor, tile);
        const auto checkTexture = [&](ProductId material, ProductId texture)
        {
            ASSERT_TRUE(products.contains(material));
            EXPECT_TRUE(products.contains(texture));
            ASSERT_EQ(products.at(material).size(), 1U);
            EXPECT_EQ(products.at(material).front().Edge.To, GraphNode{texture});
        };
        checkTexture(brick, {.Asset = id("/Game/textures/brick.png")});
        checkTexture(tile, {.Asset = id("/Game/textures/tile.png")});
    }
}
} // namespace
} // namespace pg::build::test
