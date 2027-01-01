#include "AssetFixture.h"
#include "AssetRegistryFixture.h"
#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <InputMapping.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::asset_tools::test
{
namespace
{
using AssetCookPlan = AssetAnalysis;

constexpr ProductId kWorld{.Asset = {.Low = 0x1000}};
constexpr ProductId kMapping{.Asset = {.Low = 0x3000}};
constexpr ProductId kWall{.Asset = {.Low = 0x4000}};
constexpr ProductId kBrick{.Asset = {.Low = 0x6000}};
constexpr ProductId kTile{.Asset = {.Low = 0x6001}};
constexpr ProductId kTexture{.Asset = {.Low = 0x5000}};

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

constexpr ProductId kOverrideOnly{.Asset = {.Low = 0x1001}};
constexpr ProductId kDirectoryOnly{.Asset = {.Low = 0x1002}};
constexpr ProductId kTagOnly{.Asset = {.Low = 0x1003}};
constexpr ProductId kSamePrefix{.Asset = {.Low = 0x1004}};
constexpr ProductId kDefault{.Asset = {.Low = 0x1005}};

constexpr std::array kOwners{AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}}};
constexpr AssetDomainInputs kDomains{.Owners = kOwners};

[[nodiscard]] std::set<ProductId> ProductIds(const CookPlan& plan)
{
    std::set<ProductId> ids;
    for (const auto& product : plan.Products)
    {
        ids.insert(product.Id);
    }
    return ids;
}

[[nodiscard]] RawCookCandidate Raw(std::string_view key, std::string_view rule = {})
{
    return {.File = {.MountPrefix = "/Game", .Key = std::string(key)}, .RuleLocation = std::string(rule)};
}

TEST_F(AssetCookPlan, EffectiveClosure)
{
    Write("Wall.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"wall-data.bin","byteLength":4}]})");
    Write("Wall.gltf.meta", ReplaceFixtureValue(kMeshMeta, "@id", "4000"));
    Write("wall-data.bin", "data");
    Write("Brick.material", ReplaceFixtureValue(kMaterial, "@id", "6000"));
    Write("Tile.material", ReplaceFixtureValue(kMaterial, "@id", "6001"));
    Write("Surface.png", "fixture");
    Write("Surface.png.meta", ReplaceFixtureValue(kTextureMeta, R"("settings":)",
                                                  R"("preset":"00000000000000000000000000007001","settings":)"));
    Write("Texture.importpreset", kPreset);
    Write("Empty.prefab", Document("prefab", "2002", {}, {}));
    Write("Controls.input", kInputDocument);
    const auto nested = ReplaceFixtureValue(ReplaceFixtureValue(kSpawn, "@id", "2020"),
                                            "00000000000000000000000000002000", "00000000000000000000000000002002");
    Write("Panel.prefab", Document("prefab", "2000", Node("2001", "Hard"), nested));
    const auto placement1010 = ReplaceFixtureValue(kSpawn, "@id", "1010");
    const auto placement1020 = ReplaceFixtureValue(kSpawn, "@id", "1020");
    Write("Origin.scene", Document("scene", "1000", {}, placement1010 + "," + placement1020, kOverride));
    Write("OverrideOnly.scene", Document("scene", "1001", {}, placement1020, kOverride));
    Write("UI/Common/Display.scene", Document("scene", "1002", {}, {}));
    Write("UI/CommonSibling/Display.scene", Document("scene", "1004", {}, {}));
    Write("Defaults.scene", Document("scene", "1005", {}, {}));
    Write("Tagged.scene", ReplaceFixtureValue(Document("scene", "1003", {}, {}), R"("nodes":)",
                                              R"("tags":["Preload.Common.Menu"],"nodes":)"));
    Write("Bad.gltf", "{");
    Write("Bad.gltf.meta", ReplaceFixtureValue(kMeshMeta, "@id", "4001"));
    Write("External.schema", "{}");

    AssetRegistry registry;
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
    const std::array mappings{
        input::MappingActivation{.Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}}},
    };
    const auto files = ScanAssets(mounts);
    const auto schema = std::ranges::find(files.Files, "/Game/external.schema", &FileRecord::Key);
    ASSERT_NE(schema, files.Files.end());
    const auto scan = registry.Refresh({
        .Mounts = mounts,
        .Analysis = {.SceneSchemaInput = &*schema, .InitialMappings = mappings, .Domains = &kDomains},
    });
    ASSERT_TRUE(scan.GlobalIssues.empty());

    constexpr std::array<std::string_view, 1> kAlwaysDirectories{"/Game/UI/Common/"};
    constexpr std::array kAlwaysTags{CookTag{.Tag = "Preload.Common"}};
    constexpr std::array<std::string_view, 1> kExcludeDirectories{"/Game/Development/"};
    constexpr std::array kExcludeTags{CookTag{.Tag = "EditorOnly"}};
    constexpr std::array kDefaults{kDefault};
    constexpr std::array kRoots{kWorld};
    CookSelection selection{
        .Mounts = mounts,
        .Domains = kDomains,
        .Roots = kRoots,
        .DefaultResources = kDefaults,
        .AlwaysCook = {.Directories = kAlwaysDirectories, .Tags = kAlwaysTags},
        .Exclude = {.Directories = kExcludeDirectories, .Tags = kExcludeTags},
    };
    const auto plan = PlanCook(scan, selection);
    ASSERT_TRUE(plan) << plan.error().Issue.Key << " " << plan.error().Issue.Reason;
    const auto selected = ProductIds(*plan);
    const std::set expectedRuntimeLocalProducts{
        kWorld, kDirectoryOnly, kTagOnly, kDefault, kBrick, kWall, kTile, kTexture, kMapping,
    };
    EXPECT_EQ(selected, expectedRuntimeLocalProducts);
    EXPECT_EQ(selected.count(kSamePrefix), 0U);
    EXPECT_EQ(selected.count(kWall), 1U);
    EXPECT_FALSE(plan->Diagnostics.empty());
    ASSERT_EQ(plan->InitialMappings.size(), 1U);
    EXPECT_EQ(plan->InitialMappings.front().Id, kMapping);

    const auto root = std::ranges::find(plan->Products, kWorld, &PlannedProduct::Id);
    ASSERT_NE(root, plan->Products.end());
    std::set<scene::PlacementId> sharedTargetSites;
    for (const auto& reference : root->References)
    {
        if (reference.Edge.To == GraphNode{kWall})
        {
            ASSERT_EQ(reference.Edge.Location.Field.Object.Placements.size(), 1U);
            sharedTargetSites.insert(reference.Edge.Location.Field.Object.Placements.front());
        }
    }
    EXPECT_EQ(sharedTargetSites.size(), 2U);
    EXPECT_TRUE(std::ranges::contains(root->Inputs, "/Game/panel.prefab", &FileRecord::Key));
    EXPECT_TRUE(std::ranges::contains(root->Inputs, "/Game/empty.prefab", &FileRecord::Key));
    EXPECT_TRUE(std::ranges::contains(root->Inputs, "/Game/external.schema", &FileRecord::Key));
    const auto wall = std::ranges::find(plan->Products, kWall, &PlannedProduct::Id);
    ASSERT_NE(wall, plan->Products.end());
    EXPECT_TRUE(std::ranges::contains(wall->Inputs, "/Game/wall-data.bin", &FileRecord::Key));
    const auto texture = std::ranges::find(plan->Products, kTexture, &PlannedProduct::Id);
    ASSERT_NE(texture, plan->Products.end());
    EXPECT_TRUE(std::ranges::contains(texture->Inputs, "/Game/texture.importpreset", &FileRecord::Key));

    constexpr std::array kExactTag{CookTag{.Tag = "Preload.Common", .IncludeChildTags = false}};
    selection.AlwaysCook.Tags = kExactTag;
    const auto exact = PlanCook(scan, selection);
    ASSERT_TRUE(exact) << exact.error().Issue.Reason;
    EXPECT_EQ(ProductIds(*exact).count(kTagOnly), 0U);
    selection.AlwaysCook.Tags = kAlwaysTags;

    constexpr std::array kOverrideRoots{kOverrideOnly};
    selection.Roots = kOverrideRoots;
    const auto overridePlan = PlanCook(scan, selection);
    ASSERT_TRUE(overridePlan) << overridePlan.error().Issue.Reason;
    const auto overriddenOnly = ProductIds(*overridePlan);
    EXPECT_EQ(overriddenOnly.count(kBrick), 0U);

    std::error_code error;
    ASSERT_TRUE(fs::remove(WorkspaceRoot() / "Surface.png", error)) << error.message();
    ASSERT_TRUE(fs::remove(WorkspaceRoot() / "Surface.png.meta", error)) << error.message();
    Write("Development/Surface.png", "fixture");
    Write("Development/Surface.png.meta", kTextureMeta);
    const auto excluded =
        PlanCook(registry.Refresh({.Mounts = mounts, .Analysis = {.InitialMappings = mappings, .Domains = &kDomains}}),
                 selection);
    ASSERT_FALSE(excluded);
    ASSERT_EQ(excluded.error().Chain.size(), 2U);
    const auto expectedChainVia1020AndBaseColorTexture =
        (std::array<std::string_view, 2>{"/overrides/0/original/json", "/baseColorTexture"});
    const auto& excludedChain = excluded.error().Chain;
    EXPECT_EQ(excludedChain.front().Location.Pointer, expectedChainVia1020AndBaseColorTexture.front());
    EXPECT_EQ(excludedChain.back().Location.Pointer, expectedChainVia1020AndBaseColorTexture.back());
    EXPECT_EQ(excludedChain.front().Location.Field.Object.Placements,
              (std::vector<scene::PlacementId>{{.Low = 0x1020}}));
    EXPECT_EQ(excluded.error().Issue.Key, "/Game/development/surface.png");
}

TEST_F(AssetCookPlan, SelectionErrors)
{
    Write("Origin.scene", Document("scene", "1000", {}, {}));
    Write("Bad.gltf", R"({"asset":{"version":"2.0"},"buffers":[{"uri":"bad-data.bin","byteLength":4},false]})");
    Write("bad-data.bin", "data");
    Write("readme.txt", "document");
    Write("Bad.gltf.meta", ReplaceFixtureValue(ReplaceFixtureValue(kMeshMeta, "@id", "4001"), R"("settings":)",
                                               R"("tags":["EditorOnly"],"settings":)"));
    const auto sidecar = Raw("/Game/bad.gltf.meta");
    const auto source = Raw("/Game/bad.gltf");
    const auto auxiliary = Raw("/Game/bad-data.bin");
    const auto readme = Raw("/Game/readme.txt");
    const std::array candidates{sidecar, source, auxiliary, readme};

    AssetRegistry registry;
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &kDomains}};
    const auto scan = registry.Refresh(request);
    constexpr std::array kRoots{kWorld};
    CookSelection selection{.Mounts = mounts, .Domains = kDomains, .Roots = kRoots, .RawCandidates = candidates};
    const auto unselectedBadModel = PlanCook(scan, selection);
    ASSERT_TRUE(unselectedBadModel) << unselectedBadModel.error().Issue.Reason;
    const auto& rawMembers = unselectedBadModel->RawMembers;
    const std::vector expectedUnmanagedFiles{readme.File};
    EXPECT_EQ(rawMembers, expectedUnmanagedFiles);
    EXPECT_FALSE(unselectedBadModel->Diagnostics.empty());

    selection.Mode = CookMode::kProjectCI;
    EXPECT_FALSE(PlanCook(scan, selection).has_value());
    selection.Mode = CookMode::kDevelopment;
    selection.Coverage = CookCoverage::kAll;
    EXPECT_FALSE(PlanCook(scan, selection).has_value());
    constexpr std::array kExcludeEditor{CookTag{.Tag = "EditorOnly"}};
    selection.Exclude.Tags = kExcludeEditor;
    const auto prunedAll = PlanCook(scan, selection);
    ASSERT_TRUE(prunedAll) << prunedAll.error().Issue.Reason;
    EXPECT_EQ(ProductIds(*prunedAll), (std::set{kWorld}));
    selection.Exclude.Tags = {};
    selection.Mode = CookMode::kShipping;
    const auto shippingAll = PlanCook(scan, selection);
    EXPECT_FALSE(shippingAll.has_value());
    selection.Coverage = CookCoverage::kClosure;
    const auto empty = PlanCook(scan, selection);
    ASSERT_TRUE(empty) << empty.error().Issue.Reason;
    EXPECT_TRUE(empty->RawMembers.empty());
    const std::array allowed{Raw("/Game/readme.txt", "/shipping/files/0")};
    selection.RawCandidates = allowed;
    const auto shipping = PlanCook(scan, selection);
    ASSERT_TRUE(shipping) << shipping.error().Issue.Reason;
    EXPECT_EQ(shipping->RawMembers, expectedUnmanagedFiles);
    const std::array conflicting{Raw("/Game/bad-data.bin", "/shipping/files/0")};
    selection.RawCandidates = conflicting;
    const auto conflict = PlanCook(scan, selection);
    ASSERT_FALSE(conflict);
    EXPECT_EQ(conflict.error().Issue.Location, "/shipping/files/0");
    EXPECT_TRUE(conflict.error().Issue.Reason.contains("/Game/bad.gltf#/buffers/0/uri"));

    selection.Mode = CookMode::kDevelopment;
    selection.RawCandidates = {};
    auto stale = scan;
    stale.Stale = true;
    const auto staleScan = PlanCook(stale, selection);
    EXPECT_FALSE(staleScan.has_value());
    EXPECT_FALSE(PlanCook({}, selection).has_value());

    constexpr std::array<std::string_view, 1> kExtraDirectory{"/Game/New/"};
    selection.AlwaysCook.Directories = kExtraDirectory;
    const auto before = PlanCook(scan, selection);
    ASSERT_TRUE(before) << before.error().Issue.Reason;
    Write("New/Extra.scene", Document("scene", "1002", {}, {}));
    const auto updated = PlanCook(registry.Refresh(request), selection);
    ASSERT_TRUE(updated) << updated.error().Issue.Reason;
    EXPECT_EQ(updated->Products.size(), before->Products.size() + 1U);

    Write("Duplicate.scene", Document("scene", "1002", {}, {}));
    selection.AlwaysCook = {};
    const auto duplicateOutsideClosure = PlanCook(registry.Refresh(request), selection);
    ASSERT_FALSE(duplicateOutsideClosure);
    EXPECT_EQ(duplicateOutsideClosure.error().Issue.Category, AssetIssueCategory::kDuplicateIdentity);
}

TEST_F(AssetCookPlan, ExternalAndCycles)
{
    Write("Wall.gltf", kGltf);
    Write("Wall.gltf.meta", ReplaceFixtureValue(kMeshMeta, "@id", "4000"));
    Write("Origin.scene", Document("scene", "1000", Node("2001", "Soft", "Runtime", "External"), {}));
    constexpr AssetOwner kProvider{.Domain = AssetDomain::kProjectPlugin, .Id = "provider"};
    constexpr std::array kExternalOwners{kOwners.front(), AssetOwnerPolicy{.Owner = kProvider, .Enabled = false}};
    constexpr std::array kDeclarations{
        ExternalProductDeclaration{
            .Id = kBrick,
            .Owner = kProvider,
            .ProviderPluginId = kProvider.Id,
            .Kind = AssetKind::kMaterial,
            .DeclarationKey = "/Release/materials.catalog",
            .Digest = 13,
        },
    };
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot(), .Owner = "game"}};
    constexpr std::array kRoots{kWorld};
    AssetRegistry registry;
    CookSelection selection{
        .Mounts = mounts,
        .Domains = {.Owners = kExternalOwners, .TrustedExternalProducts = kDeclarations},
        .Roots = kRoots,
    };
    ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &selection.Domains}};
    const auto softExternal = PlanCook(registry.Refresh(request), selection);
    ASSERT_TRUE(softExternal) << softExternal.error().Issue.Reason;
    const auto externalCopies = ProductIds(*softExternal).count(kBrick);
    EXPECT_EQ(externalCopies, 0U);
    const auto root = std::ranges::find(softExternal->Products, kWorld, &PlannedProduct::Id);
    ASSERT_NE(root, softExternal->Products.end());
    ASSERT_EQ(root->References.size(), 2U);
    const auto external = std::ranges::find_if(root->References, [](const PlannedReference& reference)
                                               { return reference.Provider.has_value(); });
    ASSERT_NE(external, root->References.end());
    const auto& provider = external->Provider;
    if (!provider)
    {
        FAIL() << "External reference has no provider";
    }
    EXPECT_EQ(external->Kind, AssetKind::kMaterial);
    EXPECT_EQ(provider->Id, "provider");
    EXPECT_EQ(provider->Digest, 13U);
    EXPECT_FALSE(provider->Required);

    Write("Origin.scene", Document("scene", "1000", Node("2001", "Hard", "Runtime", "External"), {}));
    const auto missingRequiredProvider = PlanCook(registry.Refresh(request), selection);
    EXPECT_FALSE(missingRequiredProvider.has_value());
    constexpr std::array<std::string_view, 1> kRequired{"provider"};
    selection.Domains.RequiredExternal = kRequired;
    const auto hardExternal = PlanCook(registry.Refresh(request), selection);
    ASSERT_TRUE(hardExternal) << hardExternal.error().Issue.Reason;
    EXPECT_EQ(ProductIds(*hardExternal).count(kBrick), 0U);

    constexpr std::array kSceneFields{
        ResourceFieldSchema{
            .Component = scene::kSceneRenderableComponent,
            .Field = scene::kSceneMaterialField,
            .ExpectedKind = AssetKind::kScene,
            .AllowedOverrides = {.Load = ReferenceLoad::kSoft},
        },
    };
    selection.Domains = kDomains;
    request.Analysis.ResourceFields = kSceneFields;
    const auto sceneReference = [](std::string_view node, std::string_view load, std::string_view target)
    {
        return ReplaceFixtureValue(Node(node, load), "00000000000000000000000000006000",
                                   "0000000000000000000000000000" + std::string(target));
    };
    Write("Origin.scene", Document("scene", "1000", sceneReference("2001", "Soft", "1000"), {}));
    const auto self = PlanCook(registry.Refresh(request), selection);
    ASSERT_TRUE(self) << self.error().Issue.Reason;
    EXPECT_EQ(self->Products.size(), 2U);

    Write("Origin.scene", Document("scene", "1000", sceneReference("2001", "Hard", "1001"), {}));
    Write("Other.scene", Document("scene", "1001", sceneReference("2002", "Soft", "1000"), {}));
    const auto mixed = PlanCook(registry.Refresh(request), selection);
    ASSERT_TRUE(mixed) << mixed.error().Issue.Reason;
    EXPECT_EQ(mixed->Products.size(), 3U);

    Write("Other.scene", Document("scene", "1001", sceneReference("2002", "Hard", "1000"), {}));
    const auto hardCycle = PlanCook(registry.Refresh(request), selection);
    ASSERT_FALSE(hardCycle);
    EXPECT_EQ(hardCycle.error().Issue.Category, AssetIssueCategory::kDependencyCycle);
}
TEST_F(AssetCookPlan, InitialMappingPriorities)
{
    Write("Game/Controls.input", kInputDocument);
    Write("Game/Menu.input",
          ReplaceFixtureValue(kInputDocument, "00000000000000000000000000003000", "00000000000000000000000000003001"));
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot() / "Game", .Owner = "game"},
    };
    constexpr std::array kInitialMappings{
        input::MappingActivation{.Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 1}}, .Priority = 17},
        input::MappingActivation{.Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}}, .Priority = -4},
    };
    const ScanRequest request{
        .Mounts = mounts,
        .Analysis = {.InitialMappings = kInitialMappings, .Domains = &kDomains},
        .Cache = {.Directory = WorkspaceRoot() / "Cache", .Access = AssetCacheAccess::kBuildToolWrite},
    };
    CookSelection selection{.Mounts = mounts, .Domains = kDomains};
    AssetRegistry registry;
    const auto cold = registry.Refresh(request);
    ASSERT_TRUE(cold.Issues.empty());
    EXPECT_TRUE(cold.Cache.HitKeys.empty());
    const auto warm = registry.Refresh(request);
    ASSERT_TRUE(warm.Issues.empty());
    ASSERT_EQ(warm.Cache.HitKeys.size(), 2U);
    for (const auto* scan : {&cold, &warm})
    {
        const auto plan = PlanCook(*scan, selection);
        ASSERT_TRUE(plan) << plan.error().Issue.Reason;
        ASSERT_EQ(plan->InitialMappings.size(), 2U);
        EXPECT_EQ(plan->InitialMappings.at(0).Id, (ProductId{.Asset = {.Low = 0x3001}}));
        EXPECT_EQ(plan->InitialMappings.at(0).Priority, 17);
        EXPECT_EQ(plan->InitialMappings.at(1).Id, kMapping);
        EXPECT_EQ(plan->InitialMappings.at(1).Priority, -4);
    }
    constexpr std::array kExpectedMappings{
        PlannedInitialMapping{.Id = {.Asset = {.Low = 0x3001}}, .Priority = 17},
        PlannedInitialMapping{.Id = kMapping, .Priority = -4},
    };
    selection.InitialMappings = kExpectedMappings;
    const auto explicitMatch = PlanCook(warm, selection);
    ASSERT_TRUE(explicitMatch) << explicitMatch.error().Issue.Reason;
    EXPECT_TRUE(std::ranges::equal(explicitMatch->InitialMappings, kExpectedMappings));

    auto mismatched = kExpectedMappings;
    mismatched.front().Priority = 0;
    selection.InitialMappings = mismatched;
    const auto wrongPriority = PlanCook(warm, selection);
    ASSERT_FALSE(wrongPriority);
    EXPECT_EQ(wrongPriority.error().Issue.Location, "/input/initialMappings");

    mismatched = kExpectedMappings;
    std::ranges::reverse(mismatched);
    EXPECT_FALSE(PlanCook(warm, selection).has_value());
}

TEST_F(AssetCookPlan, RawMountScope)
{
    Write("Runtime/Anchor.scene", Document("scene", "1000", {}, {}));
    Write("Editor/Anchor.scene", Document("scene", "1001", {}, {}));
    Write("Disabled/Anchor.scene", Document("scene", "1002", {}, {}));
    Write("Runtime/readme.txt", "runtime");
    Write("Editor/readme.txt", "editor");
    Write("Disabled/readme.txt", "disabled");
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = WorkspaceRoot() / "Runtime", .Owner = "game"},
        AssetMount{
            .VirtualPrefix = "/Editor",
            .PhysicalRoot = WorkspaceRoot() / "Editor",
            .Owner = "game",
            .Scope = AssetScope::kEditor,
        },
        AssetMount{.VirtualPrefix = "/Disabled", .PhysicalRoot = WorkspaceRoot() / "Disabled", .Owner = "disabled"},
    };
    constexpr std::array kRawOwners{
        kOwners.front(),
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProjectPlugin, .Id = "disabled"}, .Enabled = false},
    };
    const AssetDomainInputs rawDomains{.Owners = kRawOwners};
    const auto files = ScanAssets(mounts);
    ASSERT_TRUE(files.Complete);
    std::vector<RawCookCandidate> candidates;
    for (const auto& file : files.Files)
    {
        const auto raw = ReadAssetInput(file, "readme.txt", files.Files);
        ASSERT_TRUE(raw) << raw.error().Reason;
        candidates.push_back({.File = *raw, .RuleLocation = {}});
    }
    ASSERT_EQ(candidates.size(), 3U);
    AssetRegistry registry;
    const auto scan = registry.Refresh({.Mounts = mounts, .Analysis = {.Domains = &rawDomains}});
    ASSERT_TRUE(scan.Issues.empty());
    CookSelection selection{.Mounts = mounts, .Domains = rawDomains, .RawCandidates = candidates};
    const auto development = PlanCook(scan, selection);
    ASSERT_TRUE(development) << development.error().Issue.Reason;
    ASSERT_EQ(development->RawMembers.size(), 1U);
    EXPECT_EQ(development->RawMembers.front().Key, "/Game/readme.txt");

    selection.Mode = CookMode::kShipping;
    for (auto& candidate : candidates)
    {
        candidate.RuleLocation = "/shipping/files/0";
        selection.RawCandidates = std::span{&candidate, 1};
        const auto shipping = PlanCook(scan, selection);
        if (candidate.File.Key == "/Game/readme.txt")
        {
            ASSERT_TRUE(shipping) << shipping.error().Issue.Reason;
            EXPECT_EQ(shipping->RawMembers, (std::vector{candidate.File}));
        }
        else
        {
            ASSERT_FALSE(shipping);
            EXPECT_EQ(shipping.error().Issue.Key, candidate.File.Key);
            EXPECT_EQ(shipping.error().Issue.Location, candidate.RuleLocation);
        }
    }
}
} // namespace
} // namespace pg::asset_tools::test
