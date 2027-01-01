#include "AssetFixture.h"
#include "AssetGraphs.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <InputMapping.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools::test
{
namespace
{
using AssetGraphs = AssetAnalysis;
using namespace detail;

constexpr ProductId kWorld{.Asset = {.Low = 0x1000}};
constexpr ProductId kPanel{.Asset = {.Low = 0x2000}};
constexpr ProductId kMapping{.Asset = {.Low = 0x3000}};
constexpr ProductId kWall{.Asset = {.Low = 0x4000}};
constexpr ProductId kBrick{.Asset = {.Low = 0x6000}};
constexpr ProductId kTile{.Asset = {.Low = 0x6001}};
constexpr ProductId kTexture{.Asset = {.Low = 0x5000}};
constexpr std::string_view kWorldKey = "/Game/world.scene";
constexpr std::string_view kPanelKey = "/Game/panel.prefab";
constexpr std::string_view kTileKey = "/Game/tile.material";
constexpr std::string_view kDataKey = "/Game/wall-data.bin";

constexpr std::string_view kSpawn = R"({"id":"0000000000000000000000000000@id",
    "asset":"00000000000000000000000000002000","kind":"prefab","parent":null})";
constexpr std::string_view kNode = R"({"id":"0000000000000000000000000000@node","name":"Panel",
    "parent":null,"components":[{"id":"70672e7363656e650000000000000002","fields":[
    {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000004000\"}","reference":null}},
    {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006000\",\"load\":\"@load\",\"scope\":\"@scope\",\"location\":\"@location\"}",
    "reference":null}}]}]})";
constexpr std::string_view kOverride = R"({"top":"00000000000000000000000000001020",
    "object":{"placements":[],"node":"00000000000000000000000000002001"},
    "component":"70672e7363656e650000000000000002","field":"00000000000000000000000000000002",
    "original":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006001\",\"load\":\"Hard\"}","reference":null}})";
constexpr std::string_view kMaterial =
    R"({"version":1,"asset":"0000000000000000000000000000@id","baseColorTexture":"00000000000000000000000000005000"})";
constexpr std::string_view kMeshMeta =
    R"({"version":1,"asset":"0000000000000000000000000000@id","importer":"StaticMesh","settings":{}})";
constexpr std::string_view kTextureMeta =
    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})";

std::string Node(std::string_view id, std::string_view load, std::string_view scope = "Runtime",
                 std::string_view location = "Local")
{
    auto node = ReplaceFixtureValue(kNode, "@node", id);
    node = ReplaceFixtureValue(node, "@load", load);
    node = ReplaceFixtureValue(node, "@scope", scope);
    return ReplaceFixtureValue(node, "@location", location);
}

std::string Document(std::string_view kind, std::string_view id, std::string_view nodes, std::string_view placements,
                     std::string_view overrides = {})
{
    return R"({"version":2,"kind":")" + std::string(kind) + R"(","asset":"0000000000000000000000000000)" +
           std::string(id) + R"(","nodes":[)" + std::string(nodes) + R"(],"placements":[)" + std::string(placements) +
           R"(],"overrides":[)" + std::string(overrides) + "]}";
}

void WriteProducts(const fs::path& root)
{
    WriteAssetFixture(root / "Wall.gltf",
                      R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Wall-Data.bin","byteLength":4}]})");
    WriteAssetFixture(root / "Wall.gltf.meta", ReplaceFixtureValue(kMeshMeta, "@id", "4000"));
    WriteAssetFixture(root / "Wall-Data.bin", "data");
    WriteAssetFixture(root / "Unused.gltf", kGltf);
    WriteAssetFixture(root / "Unused.gltf.meta", ReplaceFixtureValue(kMeshMeta, "@id", "4001"));
    WriteAssetFixture(root / "Surface.png", "fixture");
    WriteAssetFixture(root / "Surface.png.meta", kTextureMeta);
    WriteAssetFixture(root / "Brick.material", ReplaceFixtureValue(kMaterial, "@id", "6000"));
    WriteAssetFixture(root / "Tile.material", ReplaceFixtureValue(kMaterial, "@id", "6001"));
}

RefreshResult ScanGame(AssetRegistry& registry, const fs::path& root, bool checked = true)
{
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    const std::array owners{AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}}};
    const AssetDomainInputs domains{.Owners = owners};
    const std::array mappings{
        input::MappingActivation{.Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}}},
    };
    return registry.Refresh({
        .Mounts = mounts,
        .Analysis = {.InitialMappings = mappings, .Domains = checked ? &domains : nullptr},
    });
}

GraphEdge Edge(GraphNode from, GraphNode to, GraphEdgeKind kind, std::string_view pointer)
{
    return {
        .From = std::move(from),
        .To = std::move(to),
        .Kind = kind,
        .Location = {.Key = "/Fixture", .Pointer = std::string(pointer)},
        .Resolution = GraphResolution::kMounted,
    };
}

TEST_F(AssetGraphs, CycleMatrix)
{
    const ProductId one{.Asset = kWall.Asset, .SubId = 1};
    const ProductId three{.Asset = kWall.Asset, .SubId = 3};
    auto forward = Edge(one, three, GraphEdgeKind::kReference, "/one");
    auto back = Edge(three, one, GraphEdgeKind::kReference, "/three");
    auto self = Edge(kWorld, kWorld, GraphEdgeKind::kReference, "/self");
    self.Policy.Load = ReferenceLoad::kSoft;
    auto weak = Edge(three, one, GraphEdgeKind::kWeakObservation, "/weak");
    const BuildTaskNode first{.Product = one};
    const BuildTaskNode second{.Product = three};
    const AnalyzedProject allowed{
        .Reference = {forward, self},
        .Ownership = {weak},
    };
    const auto acyclic = BuildGraphs(allowed);
    EXPECT_TRUE(acyclic.GetIssues().empty());
    EXPECT_TRUE(acyclic.Referencers(one, GraphRelation::kOwnership).empty());

    auto mixed = allowed;
    back.Policy.Load = ReferenceLoad::kSoft;
    mixed.Reference.push_back(back);
    const auto mixedGraph = BuildGraphs(mixed);
    EXPECT_TRUE(mixedGraph.GetIssues().empty());
    ASSERT_EQ(mixedGraph.Impact(one, GraphRelation::kReference).size(), 1U);

    back.Policy.Load = ReferenceLoad::kHard;
    self.Policy.Load = ReferenceLoad::kHard;
    const AnalyzedProject invalid{
        .Reference = {forward, back, self},
        .Build =
            {
                Edge(first, second, GraphEdgeKind::kBuildPrerequisite, "/task-a"),
                Edge(second, first, GraphEdgeKind::kBuildPrerequisite, "/task-b"),
            },
        .Load =
            {
                Edge(one, three, GraphEdgeKind::kLoadWait, "/load-a"),
                Edge(three, one, GraphEdgeKind::kLoadWait, "/load-b"),
            },
        .Ownership =
            {
                Edge(one, three, GraphEdgeKind::kStrongOwnership, "/owner-a"),
                Edge(three, one, GraphEdgeKind::kStrongOwnership, "/owner-b"),
            },
    };
    const auto cyclic = BuildGraphs(invalid);
    ASSERT_EQ(cyclic.GetIssues().size(), 5U);
    const auto firstId = FormatAssetId(kWall.Asset) + "#1";
    const auto thirdId = FormatAssetId(kWall.Asset) + "#3";
    const auto worldId = FormatAssetId(kWorld.Asset) + "#0";
    const std::array expected{
        "Reference 循环 " + firstId + " [/Fixture/one] -> " + thirdId + " [/Fixture/three] -> " + firstId,
        "Reference 循环 " + worldId + " [/Fixture/self] -> " + worldId,
        "Build 循环 Task " + firstId + " [/Fixture/task-a] -> Task " + thirdId + " [/Fixture/task-b] -> Task " +
            firstId,
        "Load 循环 " + firstId + " [/Fixture/load-a] -> " + thirdId + " [/Fixture/load-b] -> " + firstId,
        "Ownership 循环 " + firstId + " [/Fixture/owner-a] -> " + thirdId + " [/Fixture/owner-b] -> " + firstId,
    };
    for (const auto& reason : expected)
    {
        const auto found = std::ranges::find(cyclic.GetIssues(), reason, &AssetIssue::Reason);
        ASSERT_NE(found, cyclic.GetIssues().end()) << reason;
        EXPECT_EQ(found->Category, AssetIssueCategory::kDependencyCycle);
    }

    constexpr SourceNode kFirstScene{.Id = {.Low = 1}};
    constexpr SourceNode kSecondScene{.Id = {.Low = 2}};
    constexpr SourceNode kNestedPrefab{.Id = {.Low = 3}};
    const auto placementCycle = BuildGraphs({
        .Reference =
            {
                Edge(kFirstScene, kSecondScene, GraphEdgeKind::kScenePlacement, "/scene"),
                Edge(kSecondScene, kFirstScene, GraphEdgeKind::kScenePlacement, "/back"),
                Edge(kFirstScene, kNestedPrefab, GraphEdgeKind::kPrefabPlacement, "/prefab"),
                Edge(kNestedPrefab, kSecondScene, GraphEdgeKind::kScenePlacement, "/nested"),
            },
    });
    const auto sceneName = "Source " + FormatAssetId(kFirstScene.Id);
    const auto secondSceneName = "Source " + FormatAssetId(kSecondScene.Id);
    const auto prefabName = "Source " + FormatAssetId(kNestedPrefab.Id);
    const auto prefabCycle = "Prefab 循环 " + sceneName + " [/Fixture/prefab] -> " + prefabName +
                             " [/Fixture/nested] -> " + secondSceneName + " [/Fixture/back] -> " + sceneName;
    EXPECT_TRUE(std::ranges::any_of(
        placementCycle.GetIssues(), [&](const AssetIssue& issue)
        { return issue.Category == AssetIssueCategory::kPrefabRecursion && issue.Reason == prefabCycle; }));

    Write("Panel.prefab", Document("prefab", "2000", {}, ReplaceFixtureValue(kSpawn, "@id", "1010")));
    Write("Controls.input", kInputDocument);
    AssetRegistry registry;
    const auto recursive = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(recursive.Snapshot);
    EXPECT_TRUE(recursive.GlobalIssues.empty());
    EXPECT_TRUE(std::ranges::any_of(recursive.LocalIssues,
                                    [](const AssetIssue& issue)
                                    {
                                        return issue.Category == AssetIssueCategory::kPrefabRecursion &&
                                               issue.Key == kPanelKey && issue.Location == "/placements/0/asset" &&
                                               issue.Reason.contains(" -> ");
                                    }));
}

TEST_F(AssetGraphs, EffectiveEdges)
{
    WriteProducts(WorkspaceRoot());
    Write("Controls.input", kInputDocument);
    const auto soft = Node("2001", "Soft");
    const auto editor = Node("2003", "Hard", "EditorOnly");
    Write("World.scene", Document("scene", "1000", soft + "," + Node("2002", "Hard") + "," + editor, {}));
    AssetRegistry registry;
    const auto checked = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(checked.Snapshot);
    EXPECT_TRUE(checked.Issues.empty());
    ASSERT_TRUE(checked.Snapshot->ReferencesChecked());
    ASSERT_EQ(checked.Snapshot->Referencers(kBrick, GraphRelation::kReference).size(), 3U);
    EXPECT_EQ(checked.Snapshot->Referencers(kBrick, GraphRelation::kLoad).size(), 1U);
    EXPECT_EQ(checked.Snapshot->Referencers(kBrick, GraphRelation::kOwnership).size(), 1U);
    const auto effective = checked.Snapshot->EffectiveReferences(kWorld);
    EXPECT_EQ(std::ranges::count(effective, GraphNode{kBrick}, &GraphEdge::To), 2);
    const auto unchecked = ScanGame(registry, WorkspaceRoot(), false);
    ASSERT_TRUE(unchecked.Snapshot);
    EXPECT_FALSE(unchecked.Snapshot->ReferencesChecked());
    const auto observed = unchecked.Snapshot->Referencers(kBrick, GraphRelation::kReference);
    ASSERT_EQ(observed.size(), 3U);
    EXPECT_TRUE(std::ranges::all_of(observed, [](const GraphEdge& edge)
                                    { return edge.Resolution == GraphResolution::kUnchecked; }));
    EXPECT_TRUE(unchecked.Snapshot->Referencers(kBrick, GraphRelation::kLoad).empty());
    EXPECT_TRUE(unchecked.Snapshot->EffectiveReferences(kWorld).empty());

    Write("World.scene", Document("scene", "1000", soft + "," + editor, {}));
    const auto updated = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(updated.Snapshot);
    ASSERT_EQ(updated.Snapshot->Referencers(kBrick, GraphRelation::kReference).size(), 2U);
    EXPECT_TRUE(updated.Snapshot->Referencers(kBrick, GraphRelation::kLoad).empty());
    EXPECT_TRUE(updated.Snapshot->Referencers(kBrick, GraphRelation::kOwnership).empty());

    const auto left = WorkspaceRoot() / "Left";
    const auto right = WorkspaceRoot() / "Right";
    auto leftSpawn = ReplaceFixtureValue(kSpawn, "@id", "1010");
    leftSpawn = ReplaceFixtureValue(leftSpawn, R"("kind":"prefab")", R"("kind":"scene")");
    WriteAssetFixture(left / "left.scene", Document("scene", "1000", {}, leftSpawn));
    const auto entrySpawn =
        ReplaceFixtureValue(leftSpawn, "00000000000000000000000000002000", "00000000000000000000000000001000");
    WriteAssetFixture(left / "entry.scene", Document("scene", "1100", {}, entrySpawn));
    WriteAssetFixture(left / "healthy.scene", Document("scene", "1200", {}, {}));
    auto rightSpawn = ReplaceFixtureValue(kSpawn, "@id", "2010");
    rightSpawn =
        ReplaceFixtureValue(rightSpawn, "00000000000000000000000000002000", "00000000000000000000000000001000");
    rightSpawn = ReplaceFixtureValue(rightSpawn, R"("kind":"prefab")", R"("kind":"scene")");
    WriteAssetFixture(right / "right.scene", Document("scene", "2000", {}, rightSpawn));
    constexpr AssetOwner kLeft{.Domain = AssetDomain::kProjectPlugin, .Id = "left"};
    constexpr AssetOwner kRight{.Domain = AssetDomain::kProjectPlugin, .Id = "right"};
    const std::array leftDeps{AssetDomainDependency{.Target = kRight}};
    const std::array rightDeps{AssetDomainDependency{.Target = kLeft}};
    const std::array owners{
        AssetOwnerPolicy{.Owner = kLeft, .Dependencies = leftDeps},
        AssetOwnerPolicy{.Owner = kRight, .Dependencies = rightDeps},
    };
    const AssetDomainInputs domains{.Owners = owners};
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Left", .PhysicalRoot = left, .Owner = "left"},
        AssetMount{.VirtualPrefix = "/Right", .PhysicalRoot = right, .Owner = "right"},
    };
    const auto merged = registry.Refresh({.Mounts = mounts, .Analysis = {.Domains = &domains}});
    ASSERT_TRUE(merged.Snapshot);
    EXPECT_TRUE(merged.GlobalIssues.empty());
    EXPECT_TRUE(std::ranges::any_of(merged.LocalIssues,
                                    [](const AssetIssue& issue)
                                    {
                                        return issue.Category == AssetIssueCategory::kDependencyCycle &&
                                               issue.Reason.contains("Reference") &&
                                               issue.Reason.contains("/Left/left.scene") &&
                                               issue.Reason.contains("/Right/right.scene");
                                    }));
    constexpr std::array<std::string_view, 3> kFailingRoots{
        "/Left/entry.scene",
        "/Left/left.scene",
        "/Right/right.scene",
    };
    for (const auto key : kFailingRoots)
    {
        SCOPED_TRACE(key);
        const auto* root = merged.Snapshot->FindSourceAt(key);
        ASSERT_NE(root, nullptr);
        EXPECT_EQ(root->Status, AssetStatus::kInvalid);
        const auto issue = std::ranges::find_if(root->Analysis.Issues,
                                                [&](const AssetIssue& problem)
                                                {
                                                    return problem.Category == AssetIssueCategory::kInvalidDocument &&
                                                           problem.Key == key &&
                                                           problem.Reason.contains("PlacementCycle");
                                                });
        EXPECT_NE(issue, root->Analysis.Issues.end());
        if (issue != root->Analysis.Issues.end())
        {
            EXPECT_TRUE(std::ranges::contains(merged.LocalIssues, *issue));
        }
        const auto product = merged.Snapshot->FindProduct({.Asset = root->Analysis.Id});
        ASSERT_EQ(product.size(), 1U);
        EXPECT_EQ(product.front().Source, root);
    }
    const auto valid = merged.Snapshot->FindSources({.Kind = AssetKind::kScene, .Status = AssetStatus::kValid});
    ASSERT_EQ(valid.size(), 1U);
    EXPECT_EQ(valid.front()->Analysis.Key, "/Left/healthy.scene");
}

TEST_F(AssetGraphs, OriginReferences)
{
    WriteProducts(WorkspaceRoot());
    Write("Controls.input", kInputDocument);
    // 两处放置显式等待同一网格，验证 Hard 依赖去重。
    const auto panel = ReplaceFixtureValue(Node("2001", "Hard"), R"(4000\"})", R"(4000\",\"load\":\"Hard\"})");
    Write("Panel.prefab", Document("prefab", "2000", panel, {}));
    Write("World.scene",
          Document("scene", "1000", {},
                   ReplaceFixtureValue(kSpawn, "@id", "1010") + "," + ReplaceFixtureValue(kSpawn, "@id", "1020"),
                   kOverride));
    AssetTree before;
    CaptureAssetTree(WorkspaceRoot(), before);
    AssetRegistry registry;
    const auto result = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(result.Snapshot);
    EXPECT_TRUE(result.Issues.empty());

    const auto tileAuthored = result.Snapshot->Referencers(kTile, GraphRelation::kReference);
    ASSERT_EQ(tileAuthored.size(), 1U);
    EXPECT_EQ(tileAuthored.front().Location.Key, kWorldKey);
    EXPECT_EQ(tileAuthored.front().Location.Pointer, "/overrides/0/original/json");
    EXPECT_EQ(tileAuthored.front().Location.Field.Object.Placements,
              (std::vector<scene::PlacementId>{{.Low = 0x1020}}));
    const auto brickAuthored = result.Snapshot->Referencers(kBrick, GraphRelation::kReference);
    ASSERT_EQ(brickAuthored.size(), 1U);
    EXPECT_EQ(brickAuthored.front().Location.Key, kPanelKey);
    const auto panelUsers = result.Snapshot->Referencers(SourceNode{.Id = kPanel.Asset}, GraphRelation::kReference);
    ASSERT_EQ(panelUsers.size(), 2U);
    EXPECT_EQ(panelUsers.front().From, GraphNode{kWorld});

    const auto tileLoad = result.Snapshot->Referencers(kTile, GraphRelation::kLoad);
    const auto brickLoad = result.Snapshot->Referencers(kBrick, GraphRelation::kLoad);
    ASSERT_EQ(tileLoad.size(), 1U);
    ASSERT_EQ(brickLoad.size(), 1U);
    EXPECT_EQ(tileLoad.front().From, GraphNode{kWorld});
    EXPECT_EQ(brickLoad.front().From, GraphNode{kWorld});
    EXPECT_EQ(tileLoad.front().Location.Field.Object.Placements, (std::vector<scene::PlacementId>{{.Low = 0x1020}}));
    EXPECT_EQ(brickLoad.front().Location.Field.Object.Placements, (std::vector<scene::PlacementId>{{.Low = 0x1010}}));

    const auto waits = result.Snapshot->Dependencies(kWorld, GraphRelation::kLoad);
    EXPECT_EQ(std::ranges::count(waits, GraphNode{kWall}, &GraphEdge::To), 1);
    const auto textureImpact = result.Snapshot->Impact(kTexture, GraphRelation::kReference);
    const auto worldImpact = std::ranges::find(textureImpact, GraphNode{kWorld}, &GraphImpact::Node);
    ASSERT_NE(worldImpact, textureImpact.end());
    ASSERT_EQ(worldImpact->Path.size(), 2U);
    EXPECT_EQ(worldImpact->Path.back().Location.Pointer, "/overrides/0/original/json");

    const auto fileImpact = result.Snapshot->Impact(FileNode{.Key = std::string(kDataKey)}, GraphRelation::kBuild);
    std::vector<ProductId> products;
    for (const auto& impact : fileImpact)
    {
        if (const auto* product = std::get_if<ProductId>(&impact.Node))
        {
            products.push_back(*product);
            EXPECT_EQ(impact.Path.front().Location.Pointer, "/buffers/0/uri");
        }
    }
    EXPECT_EQ(products, (std::vector<ProductId>{kWall}));
    const auto mappingUsers = result.Snapshot->Referencers(kMapping, GraphRelation::kReference);
    ASSERT_EQ(mappingUsers.size(), 1U);
    EXPECT_EQ(mappingUsers.front().From, (GraphNode{ProjectPolicyNode{.Key = "/Project.toml"}}));
    EXPECT_EQ(mappingUsers.front().Location.Pointer, "/input/initialMappings/0/id");

    std::error_code error;
    ASSERT_TRUE(fs::remove(WorkspaceRoot() / "Tile.material", error)) << error.message();
    const auto missing = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(missing.Snapshot);
    EXPECT_TRUE(missing.GlobalIssues.empty());
    EXPECT_TRUE(std::ranges::any_of(missing.LocalIssues,
                                    [](const AssetIssue& issue)
                                    {
                                        return issue.Category == AssetIssueCategory::kUnresolvedReference &&
                                               issue.Key == kWorldKey && issue.Location == "/overrides/0/original/json";
                                    }));
    const auto broken = missing.Snapshot->Referencers(kTile, GraphRelation::kReference);
    ASSERT_EQ(broken.size(), 1U);
    EXPECT_EQ(broken.front().Resolution, GraphResolution::kRejected);
    EXPECT_TRUE(missing.Snapshot->Referencers(kTile, GraphRelation::kLoad).empty());

    Write("Tile.material", ReplaceFixtureValue(kMaterial, "@id", "6001"));
    const auto recovered = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(recovered.Snapshot);
    EXPECT_TRUE(recovered.Issues.empty());
    EXPECT_EQ(recovered.Snapshot->Referencers(kTile, GraphRelation::kLoad).size(), 1U);
    AssetTree after;
    CaptureAssetTree(WorkspaceRoot(), after);
    EXPECT_EQ(before, after);
}

TEST_F(AssetGraphs, ReferencersCrossScenePlacements)
{
    WriteProducts(WorkspaceRoot());
    Write("Controls.input", kInputDocument);
    constexpr ProductId kChild{.Asset = {.Low = 0x2000}};
    auto placement = ReplaceFixtureValue(kSpawn, "@id", "1010");
    placement = ReplaceFixtureValue(placement, R"("kind":"prefab")", R"("kind":"scene")");
    Write("World.scene", Document("scene", "1000", {}, placement));
    Write("Child.scene", Document("scene", "2000", Node("2001", "Hard"), {}));

    AssetRegistry registry;
    const auto result = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(result.Snapshot);
    ASSERT_TRUE(result.Issues.empty());
    const auto impact = result.Snapshot->Impact(kBrick, GraphRelation::kReference);
    const auto world = std::ranges::find(impact, GraphNode{kWorld}, &GraphImpact::Node);
    ASSERT_NE(world, impact.end());
    ASSERT_EQ(world->Path.size(), 3U);
    const auto& field = world->Path.at(0);
    const auto& declaration = world->Path.at(1);
    const auto& place = world->Path.at(2);
    EXPECT_EQ(field.From, GraphNode{kChild});
    EXPECT_EQ(field.To, GraphNode{kBrick});
    EXPECT_EQ(field.Location.Key, "/Game/child.scene");
    EXPECT_EQ(field.Location.Pointer, "/nodes/0/components/0/fields/1/value/json");
    EXPECT_EQ(declaration.To, field.From);
    EXPECT_EQ(declaration.Kind, GraphEdgeKind::kProductDeclaration);
    EXPECT_EQ(declaration.From, (GraphNode{SourceNode{.Id = kChild.Asset}}));
    EXPECT_EQ(place.From, GraphNode{kWorld});
    EXPECT_EQ(place.To, declaration.From);
    EXPECT_EQ(place.Location.Key, kWorldKey);
    EXPECT_EQ(place.Location.Pointer, "/placements/0/asset");
    EXPECT_EQ(place.Location.Field.Object.Placements, (std::vector<scene::PlacementId>{{.Low = 0x1010}}));
}

TEST_F(AssetGraphs, InvalidCompositionRetainsProductDeclaration)
{
    WriteProducts(WorkspaceRoot());
    Write("Controls.input", kInputDocument);
    Write("Panel.prefab", Document("prefab", "2000", Node("2001", "Hard"), {}));
    const auto placement = ReplaceFixtureValue(kSpawn, "@id", "1020");
    const auto invalid =
        ReplaceFixtureValue(kOverride, "00000000000000000000000000002001", "00000000000000000000000000002002");
    Write("World.scene", Document("scene", "1000", {}, placement, invalid));

    AssetRegistry registry;
    const auto result = ScanGame(registry, WorkspaceRoot());
    ASSERT_TRUE(result.Snapshot);
    EXPECT_TRUE(result.GlobalIssues.empty());
    const auto diagnose = [](const AssetIssue& issue)
    {
        return issue.Category == AssetIssueCategory::kInvalidDocument && issue.Key == kWorldKey &&
               issue.Reason.contains("MissingOverrideTarget");
    };
    const auto issue = std::ranges::find_if(result.LocalIssues, diagnose);
    ASSERT_NE(issue, result.LocalIssues.end());

    const auto* source = result.Snapshot->FindSourceAt(kWorldKey);
    ASSERT_NE(source, nullptr);
    EXPECT_EQ(source->Status, AssetStatus::kInvalid);
    EXPECT_TRUE(std::ranges::contains(source->Analysis.Issues, *issue));
    EXPECT_TRUE(result.Snapshot->FindSources({.Kind = AssetKind::kScene, .Status = AssetStatus::kValid}).empty());
    const auto declarations = result.Snapshot->FindProduct(kWorld);
    ASSERT_EQ(declarations.size(), 1U);
    EXPECT_EQ(declarations.front().Source, source);
    EXPECT_EQ(declarations.front().Declaration->Id, kWorld);
}

TEST_F(AssetGraphs, DistinctExternalPrerequisitesForSameProduct)
{
    Write("Wall.gltf", kGltf);
    Write("Wall.gltf.meta", ReplaceFixtureValue(kMeshMeta, "@id", "4000"));
    const auto soft = Node("2001", "Soft", "Runtime", "External");
    const auto hard = Node("2002", "Hard", "Runtime", "External");
    Write("World.scene", Document("scene", "1000", soft + "," + hard, {}));

    constexpr AssetOwner kProvider{.Domain = AssetDomain::kProjectPlugin, .Id = "provider"};
    const std::array owners{
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}},
        AssetOwnerPolicy{.Owner = kProvider, .Enabled = false},
    };
    const std::array external{
        ExternalProductDeclaration{
            .Id = kBrick,
            .Owner = kProvider,
            .ProviderPluginId = kProvider.Id,
            .Kind = AssetKind::kMaterial,
            .DeclarationKey = "/Release/materials.catalog",
            .Digest = 13,
        },
    };
    const AssetDomainInputs domains{.Owners = owners, .TrustedExternalProducts = external};
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
    AssetRegistry registry;
    const auto result = registry.Refresh({.Mounts = mounts, .Analysis = {.Domains = &domains}});
    ASSERT_TRUE(result.Snapshot);
    EXPECT_TRUE(result.Snapshot->ReferencesChecked());
    EXPECT_TRUE(result.GlobalIssues.empty());
    ASSERT_EQ(result.LocalIssues.size(), 1U);
    EXPECT_EQ(result.LocalIssues.front().Category, AssetIssueCategory::kForbiddenReference);
    EXPECT_EQ(result.LocalIssues.front().Location, "/nodes/1/components/0/fields/1/value/json");

    const auto authored = result.Snapshot->Referencers(kBrick, GraphRelation::kReference);
    ASSERT_EQ(authored.size(), 2U);
    EXPECT_EQ(authored.front().Policy.Load, ReferenceLoad::kSoft);
    EXPECT_EQ(authored.front().Resolution, GraphResolution::kExternal);
    EXPECT_EQ(authored.back().Policy.Load, ReferenceLoad::kHard);
    EXPECT_EQ(authored.back().Resolution, GraphResolution::kRejected);
    const auto effective = result.Snapshot->EffectiveReferences(kWorld);
    for (const auto& position : authored)
    {
        const auto found = std::ranges::find(effective, position.Location, &GraphEdge::Location);
        ASSERT_NE(found, effective.end());
        EXPECT_EQ(found->Resolution, position.Resolution);
    }
    EXPECT_TRUE(result.Snapshot->Referencers(kBrick, GraphRelation::kLoad).empty());
    EXPECT_TRUE(result.Snapshot->Referencers(kBrick, GraphRelation::kOwnership).empty());
    EXPECT_TRUE(result.Snapshot->FindProduct(kBrick).empty());
}
} // namespace
} // namespace pg::asset_tools::test
