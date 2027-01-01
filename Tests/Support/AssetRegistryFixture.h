#pragma once

#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <InputMapping.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools::test
{
inline constexpr std::string_view kInputDocument = R"({"version":2,"asset":"00000000000000000000000000003000",
    "block":true,"bindings":[{"action":"Gameplay.Jump","type":"Digital","behavior":"State",
    "device":"Keyboard","control":"Keyboard.W","consume":false}]})";

[[nodiscard]] inline std::string ReplaceFixtureValue(std::string_view original, std::string_view from,
                                                     std::string_view to)
{
    std::string changed(original);
    const auto offset = changed.find(from);
    EXPECT_NE(offset, std::string::npos);
    if (offset != std::string::npos)
    {
        changed.replace(offset, from.size(), to);
    }
    return changed;
}

// 复用 OriginGame 的场景放置、panel 渲染字段和输入映射结构，生成独立的新版作者数据。
inline constexpr std::string_view kOriginScene = R"({"version":2,"kind":"scene",
    "asset":"00000000000000000000000000001000","nodes":[],
    "placements":[{"id":"00000000000000000000000000001020","asset":"00000000000000000000000000002000",
    "kind":"prefab","parent":null}],"overrides":[{"top":"00000000000000000000000000001020",
    "object":{"placements":[],"node":"00000000000000000000000000002001"},
    "component":"70672e7363656e650000000000000002","field":"00000000000000000000000000000002",
    "original":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006001\"}","reference":null}}]})";

inline constexpr std::string_view kOriginPanel = R"({"version":2,"kind":"prefab",
    "asset":"00000000000000000000000000002000","nodes":[{"id":"00000000000000000000000000002001",
    "name":"Panel","parent":null,"components":[{"id":"70672e7363656e650000000000000002","fields":[
    {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000004000\"}","reference":null}},
    {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006000\"}","reference":null}}]}]}],
    "placements":[],"overrides":[]})";

inline constexpr std::string_view kOriginTileMeta =
    R"({"version":1,"asset":"00000000000000000000000000005001","importer":"BaseColorTexture","settings":{}})";

inline void WriteOriginFixture(const fs::path& root)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Scenes/origin.scene", kOriginScene));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Prefabs/panel.prefab", kOriginPanel));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Input/Gameplay.input", kInputDocument));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(root / "Meshes/wall.gltf",
                          R"({"asset":{"version":"2.0"},"buffers":[{"uri":"wall-data.bin","byteLength":4}]})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Meshes/wall.gltf.meta",
        R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Meshes/wall-data.bin", "data"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Textures/brick.png", "BBBB"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Textures/brick.png.meta",
        R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Textures/tile.png", "TTTT"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Textures/tile.png.meta", kOriginTileMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Materials/brick.material",
        R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":"00000000000000000000000000005000"})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Materials/tile.material",
        R"({"version":1,"asset":"00000000000000000000000000006001","baseColorTexture":"00000000000000000000000000005001"})"));
}

class RegistryFixtureInputs
{
public:
    explicit RegistryFixtureInputs(const fs::path& root)
        : Mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game", .Delivery = {}}}
    {
    }

    [[nodiscard]] ScanRequest Request(const AssetCacheOptions& cache = {}) const
    {
        AnalysisContext analysis{};
        analysis.InitialMappings = kMappings;
        analysis.Domains = &kDomains;
        return {.Mounts = Mounts, .Analysis = analysis, .Cache = cache};
    }

private:
    static constexpr std::array kOwners{
        AssetOwnerPolicy{
            .Owner = {.Domain = AssetDomain::kProject, .Id = "game"},
            .DeclarationKey = "/Project.toml",
            .Dependencies = {},
        },
    };
    static constexpr AssetDomainInputs kDomains{
        .Owners = kOwners,
        .TrustedExternalProducts = {},
        .RequiredExternal = {},
    };
    static constexpr std::array kMappings{
        input::MappingActivation{
            .Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}},
            .Priority = 10,
        },
    };
    std::array<AssetMount, 1> Mounts;
};

enum class RegistryFixtureState : std::uint8_t
{
    kOriginal,
    kMoved,
    kDeleted,
    kInvalidOverride,
    kRestored,
};

inline void ExpectRegistryFiles(const RegistrySnapshot& snapshot, RegistryFixtureState state)
{
    struct ExpectedFile
    {
        std::string_view Key;
        FileRole Role;
        std::string_view Pair;
    };
    constexpr std::array kFiles{
        ExpectedFile{.Key = "/Game/input/gameplay.input", .Role = FileRole::kNativeSource, .Pair = {}},
        ExpectedFile{.Key = "/Game/materials/brick.material", .Role = FileRole::kNativeSource, .Pair = {}},
        ExpectedFile{.Key = "/Game/materials/tile.material", .Role = FileRole::kNativeSource, .Pair = {}},
        ExpectedFile{.Key = "/Game/prefabs/panel.prefab", .Role = FileRole::kNativeSource, .Pair = {}},
        ExpectedFile{.Key = "/Game/scenes/origin.scene", .Role = FileRole::kNativeSource, .Pair = {}},
        ExpectedFile{
            .Key = "/Game/textures/brick.png",
            .Role = FileRole::kExternalSource,
            .Pair = "/Game/textures/brick.png.meta",
        },
        ExpectedFile{
            .Key = "/Game/textures/brick.png.meta",
            .Role = FileRole::kSidecar,
            .Pair = "/Game/textures/brick.png",
        },
    };
    constexpr std::array kBeforeMove{
        ExpectedFile{
            .Key = "/Game/meshes/wall.gltf",
            .Role = FileRole::kExternalSource,
            .Pair = "/Game/meshes/wall.gltf.meta",
        },
        ExpectedFile{
            .Key = "/Game/meshes/wall.gltf.meta",
            .Role = FileRole::kSidecar,
            .Pair = "/Game/meshes/wall.gltf",
        },
        ExpectedFile{.Key = "/Game/meshes/wall-data.bin", .Role = FileRole::kAuxiliary, .Pair = {}},
    };
    constexpr std::array kAfterMove{
        ExpectedFile{
            .Key = "/Game/moved/wall.gltf",
            .Role = FileRole::kExternalSource,
            .Pair = "/Game/moved/wall.gltf.meta",
        },
        ExpectedFile{
            .Key = "/Game/moved/wall.gltf.meta",
            .Role = FileRole::kSidecar,
            .Pair = "/Game/moved/wall.gltf",
        },
        ExpectedFile{.Key = "/Game/moved/wall-data.bin", .Role = FileRole::kAuxiliary, .Pair = {}},
    };
    constexpr std::array kTileFiles{
        ExpectedFile{
            .Key = "/Game/textures/tile.png",
            .Role = FileRole::kExternalSource,
            .Pair = "/Game/textures/tile.png.meta",
        },
        ExpectedFile{
            .Key = "/Game/textures/tile.png.meta",
            .Role = FileRole::kSidecar,
            .Pair = "/Game/textures/tile.png",
        },
    };
    const auto check = [&](const ExpectedFile& expected)
    {
        const auto found = snapshot.FindFile(expected.Key);
        ASSERT_EQ(found.size(), 1U) << expected.Key;
        EXPECT_EQ(found.front()->Role, expected.Role);
        EXPECT_EQ(found.front()->PairedKey, expected.Pair);
    };
    const bool moved = state != RegistryFixtureState::kOriginal;
    std::ranges::for_each(kFiles, check);
    std::ranges::for_each(moved ? kAfterMove : kBeforeMove, check);
    for (const auto& file : moved ? kBeforeMove : kAfterMove)
    {
        EXPECT_TRUE(snapshot.FindFile(file.Key).empty()) << file.Key;
    }
    for (const auto& file : kTileFiles)
    {
        if (state == RegistryFixtureState::kDeleted)
        {
            EXPECT_TRUE(snapshot.FindFile(file.Key).empty()) << file.Key;
        }
        else
        {
            check(file);
        }
    }
}

struct RegistryFixtureSource
{
    std::string_view Key;
    AssetId Id;
    AssetKind Kind;
};

[[nodiscard]] constexpr auto RegistryFixtureSources(RegistryFixtureState state)
{
    return std::array{
        RegistryFixtureSource{.Key = "/Game/scenes/origin.scene", .Id = {.Low = 0x1000}, .Kind = AssetKind::kScene},
        RegistryFixtureSource{.Key = "/Game/prefabs/panel.prefab", .Id = {.Low = 0x2000}, .Kind = AssetKind::kPrefab},
        RegistryFixtureSource{
            .Key = "/Game/input/gameplay.input",
            .Id = {.Low = 0x3000},
            .Kind = AssetKind::kInputMapping,
        },
        RegistryFixtureSource{
            .Key = state == RegistryFixtureState::kOriginal ? "/Game/meshes/wall.gltf" : "/Game/moved/wall.gltf",
            .Id = {.Low = 0x4000},
            .Kind = AssetKind::kMesh,
        },
        RegistryFixtureSource{.Key = "/Game/textures/brick.png", .Id = {.Low = 0x5000}, .Kind = AssetKind::kTexture},
        RegistryFixtureSource{.Key = "/Game/textures/tile.png", .Id = {.Low = 0x5001}, .Kind = AssetKind::kTexture},
        RegistryFixtureSource{
            .Key = "/Game/materials/brick.material",
            .Id = {.Low = 0x6000},
            .Kind = AssetKind::kMaterial,
        },
        RegistryFixtureSource{
            .Key = "/Game/materials/tile.material",
            .Id = {.Low = 0x6001},
            .Kind = AssetKind::kMaterial,
        },
    };
}

inline void ExpectRegistrySources(const RegistrySnapshot& snapshot, RegistryFixtureState state)
{
    for (const auto& expected : RegistryFixtureSources(state))
    {
        SCOPED_TRACE(expected.Key);
        const auto found = snapshot.FindSource(expected.Id);
        const auto products = snapshot.FindProduct({.Asset = expected.Id, .SubId = 0});
        const auto* atKey = snapshot.FindSourceAt(expected.Key);
        if (expected.Id.Low == 0x5001 && state == RegistryFixtureState::kDeleted)
        {
            EXPECT_TRUE(found.empty());
            EXPECT_TRUE(products.empty());
            EXPECT_EQ(atKey, nullptr);
            continue;
        }
        ASSERT_EQ(found.size(), 1U);
        EXPECT_EQ(found.front(), atKey);
        EXPECT_EQ(found.front()->Analysis.Key, expected.Key);
        EXPECT_EQ(found.front()->Analysis.Kind, expected.Kind);
        const bool invalid = (state == RegistryFixtureState::kDeleted && expected.Id.Low == 0x6001) ||
                             (state == RegistryFixtureState::kInvalidOverride && expected.Id.Low == 0x1000);
        EXPECT_EQ(found.front()->Status, invalid ? AssetStatus::kInvalid : AssetStatus::kValid);
        if (expected.Kind == AssetKind::kPrefab)
        {
            EXPECT_TRUE(products.empty());
        }
        else
        {
            ASSERT_EQ(products.size(), 1U);
            EXPECT_EQ(products.front().Source, atKey);
            EXPECT_EQ(products.front().Declaration->Id, (ProductId{.Asset = expected.Id, .SubId = 0}));
            EXPECT_EQ(products.front().Declaration->Kind, expected.Kind);
        }
    }
}

[[nodiscard]] inline GraphEdge FixtureEdge(GraphNode from, GraphNode to, GraphEdgeKind kind, std::string_view key,
                                           std::string_view pointer = {},
                                           GraphResolution resolution = GraphResolution::kUnchecked,
                                           scene::FieldKey field = {})
{
    return {
        .From = std::move(from),
        .To = std::move(to),
        .Kind = kind,
        .Location = {.Key = std::string(key), .Pointer = std::string(pointer), .Field = std::move(field)},
        .Resolution = resolution,
    };
}

inline void ExpectEdgeSet(std::span<const GraphEdge> actual, std::ranges::forward_range auto&& expected)
{
    EXPECT_TRUE(std::ranges::is_permutation(actual, expected))
        << "实际边 " << testing::PrintToString(std::ranges::to<std::vector<GraphEdge>>(actual)) << "\n预期边 "
        << testing::PrintToString(std::ranges::to<std::vector<GraphEdge>>(expected));
}

inline void ExpectGraphRelation(const RegistrySnapshot& snapshot, GraphRelation relation,
                                const std::set<GraphNode>& nodes, std::span<const GraphEdge> expected)
{
    SCOPED_TRACE(testing::Message() << "关系 " << static_cast<unsigned>(relation));
    for (const auto& node : nodes)
    {
        SCOPED_TRACE(testing::PrintToString(node));
        auto outgoing = expected | std::views::filter([&](const GraphEdge& edge) { return edge.From == node; });
        auto incoming = expected | std::views::filter([&](const GraphEdge& edge) { return edge.To == node; });
        {
            SCOPED_TRACE("正向边");
            ExpectEdgeSet(snapshot.Dependencies(node, relation), outgoing);
        }
        {
            SCOPED_TRACE("反向边");
            ExpectEdgeSet(snapshot.Referencers(node, relation), incoming);
        }
    }
}

inline void ExpectRegistryEdges(const RegistrySnapshot& snapshot, RegistryFixtureState state)
{
    constexpr ProductId kScene{.Asset = {.Low = 0x1000}};
    constexpr SourceNode kPanel{.Id = {.Low = 0x2000}};
    constexpr ProductId kMapping{.Asset = {.Low = 0x3000}};
    constexpr ProductId kWall{.Asset = {.Low = 0x4000}};
    constexpr ProductId kBrick{.Asset = {.Low = 0x5000}};
    constexpr ProductId kTile{.Asset = {.Low = 0x5001}};
    constexpr ProductId kBrickMaterial{.Asset = {.Low = 0x6000}};
    constexpr ProductId kTileMaterial{.Asset = {.Low = 0x6001}};
    constexpr std::string_view kSceneKey = "/Game/scenes/origin.scene";
    constexpr std::string_view kPanelKey = "/Game/prefabs/panel.prefab";
    constexpr std::string_view kBrickKey = "/Game/textures/brick.png";
    constexpr std::string_view kTileKey = "/Game/textures/tile.png";
    constexpr std::string_view kPolicyKey = "/Project.toml";
    constexpr auto kReadInput = GraphEdgeKind::kReadInput;
    constexpr auto kPrerequisite = GraphEdgeKind::kBuildPrerequisite;
    constexpr auto kReference = GraphEdgeKind::kReference;
    constexpr auto kMounted = GraphResolution::kMounted;
    constexpr auto kRejected = GraphResolution::kRejected;
    constexpr scene::PlacementId kPlacement{.Low = 0x1020};
    const scene::FieldKey meshField{
        .Object = {.Placements = {}, .Node = {.Low = 0x2001}},
        .Component = {.High = 0x70672e7363656e65, .Low = 2},
        .Field = {.Low = 1},
    };
    auto materialField = meshField;
    materialField.Field = {.Low = 2};
    auto overrideField = materialField;
    overrideField.Object.Placements = {kPlacement};

    const bool invalid = state == RegistryFixtureState::kInvalidOverride;
    const bool deleted = state == RegistryFixtureState::kDeleted;
    const bool moved = state != RegistryFixtureState::kOriginal;
    scene::FieldKey placementField{};
    placementField.Object.Placements.push_back(kPlacement);
    const auto placement = FixtureEdge(kScene, kPanel, GraphEdgeKind::kPrefabPlacement, kSceneKey,
                                       "/placements/0/asset", kMounted, placementField);
    auto override = FixtureEdge(kScene, invalid ? kBrick : kTileMaterial, kReference, kSceneKey,
                                "/overrides/0/original/json", invalid ? kRejected : kMounted, overrideField);
    auto panelMesh = FixtureEdge(kPanel, kWall, kReference, kPanelKey, "/nodes/0/components/0/fields/0/value/json",
                                 kMounted, meshField);
    auto panelMaterial = FixtureEdge(kPanel, kBrickMaterial, kReference, kPanelKey,
                                     "/nodes/0/components/0/fields/1/value/json", kMounted, materialField);
    override.Policy.Load = ReferenceLoad::kSoft;
    panelMesh.Policy.Load = ReferenceLoad::kSoft;
    panelMaterial.Policy.Load = ReferenceLoad::kSoft;
    const auto brickTexture = FixtureEdge(kBrickMaterial, kBrick, kReference, "/Game/materials/brick.material",
                                          "/baseColorTexture", kMounted);
    const auto tileTexture = FixtureEdge(kTileMaterial, kTile, kReference, "/Game/materials/tile.material",
                                         "/baseColorTexture", deleted ? kRejected : kMounted);
    const std::array reference{
        placement,
        override,
        panelMesh,
        panelMaterial,
        brickTexture,
        tileTexture,
        FixtureEdge(ProjectPolicyNode{.Key = std::string(kPolicyKey)}, kMapping, GraphEdgeKind::kInitialMapping,
                    kPolicyKey, "/input/initialMappings/0/id"),
        FixtureEdge(SourceNode{.Id = kScene.Asset}, kScene, GraphEdgeKind::kProductDeclaration, kSceneKey, "/asset"),
    };

    const std::string_view wallKey = moved ? "/Game/moved/wall.gltf" : "/Game/meshes/wall.gltf";
    const std::string_view wallMeta = moved ? "/Game/moved/wall.gltf.meta" : "/Game/meshes/wall.gltf.meta";
    const std::string_view wallBuffer = moved ? "/Game/moved/wall-data.bin" : "/Game/meshes/wall-data.bin";
    std::vector build{
        FixtureEdge(SourceNode{.Id = kScene.Asset}, kPanel, kReadInput, kSceneKey, placement.Location.Pointer, kMounted,
                    placement.Location.Field),
        FixtureEdge(SourceNode{.Id = kWall.Asset}, FileNode{.Key = std::string(wallMeta)}, kReadInput, wallKey),
        FixtureEdge(SourceNode{.Id = kWall.Asset}, FileNode{.Key = std::string(wallBuffer)}, kReadInput, wallKey,
                    "/buffers/0/uri"),
        FixtureEdge(SourceNode{.Id = kBrick.Asset}, FileNode{.Key = "/Game/textures/brick.png.meta"}, kReadInput,
                    kBrickKey),
    };
    if (!deleted)
    {
        build.push_back(FixtureEdge(SourceNode{.Id = kTile.Asset}, FileNode{.Key = "/Game/textures/tile.png.meta"},
                                    kReadInput, kTileKey));
    }
    for (const auto& source : RegistryFixtureSources(state))
    {
        if (deleted && source.Id == kTile.Asset)
        {
            continue;
        }
        const SourceNode from{.Id = source.Id};
        build.push_back(FixtureEdge(from, FileNode{.Key = std::string(source.Key)}, kReadInput, source.Key));
        if (source.Kind != AssetKind::kPrefab)
        {
            const ProductId product{.Asset = source.Id};
            const BuildTaskNode task{.Product = product};
            build.push_back(FixtureEdge(product, task, kPrerequisite, source.Key));
            build.push_back(FixtureEdge(task, from, kPrerequisite, source.Key));
        }
    }

    auto composedMesh = panelMesh;
    composedMesh.From = kScene;
    composedMesh.Location.Field.Object.Placements = {kPlacement};
    const std::array effective{composedMesh, override, brickTexture, tileTexture};
    // Soft 场景引用仍参与影响分析，只有材质的必需纹理进入等待与强持有图。
    std::vector load{brickTexture};
    if (!deleted)
    {
        load.push_back(tileTexture);
    }
    auto ownership = load;
    for (auto& edge : load)
    {
        edge.Kind = GraphEdgeKind::kLoadWait;
    }
    for (auto& edge : ownership)
    {
        edge.Kind = GraphEdgeKind::kStrongOwnership;
    }

    // 已搬移或删除的节点仍须检查，确保刷新不会留下旧边。
    std::set<GraphNode> nodes{
        FileNode{.Key = "/Game/meshes/wall.gltf"},     FileNode{.Key = "/Game/meshes/wall.gltf.meta"},
        FileNode{.Key = "/Game/meshes/wall-data.bin"}, FileNode{.Key = "/Game/moved/wall.gltf"},
        FileNode{.Key = "/Game/moved/wall.gltf.meta"}, FileNode{.Key = "/Game/moved/wall-data.bin"},
        FileNode{.Key = std::string(kTileKey)},        FileNode{.Key = "/Game/textures/tile.png.meta"},
    };
    for (const auto& source : RegistryFixtureSources(state))
    {
        const ProductId product{.Asset = source.Id};
        nodes.emplace(SourceNode{.Id = source.Id});
        nodes.emplace(product);
        nodes.emplace(BuildTaskNode{.Product = product});
    }
    const std::array expected{
        std::pair{GraphRelation::kReference, std::span<const GraphEdge>{reference}},
        std::pair{GraphRelation::kBuild, std::span<const GraphEdge>{build}},
        std::pair{GraphRelation::kLoad, std::span<const GraphEdge>{load}},
        std::pair{GraphRelation::kOwnership, std::span<const GraphEdge>{ownership}},
    };
    for (const auto& graph : expected)
    {
        for (const auto& edge : graph.second)
        {
            nodes.insert(edge.From);
            nodes.insert(edge.To);
        }
    }
    for (const auto& [relation, edges] : expected)
    {
        ExpectGraphRelation(snapshot, relation, nodes, edges);
    }
    // 已删除的产品及无主产品的 Prefab 均须返回空集合。
    for (const auto& source : RegistryFixtureSources(state))
    {
        const ProductId product{.Asset = source.Id};
        const GraphNode from{product};
        auto edges = effective | std::views::filter([&](const GraphEdge& edge) { return edge.From == from; });
        SCOPED_TRACE(testing::Message() << "有效引用 " << source.Key);
        ExpectEdgeSet(snapshot.EffectiveReferences(product), edges);
    }
}

inline void ExpectRegistryView(const RefreshResult& result, RegistryFixtureState state)
{
    SCOPED_TRACE(static_cast<unsigned>(state));
    ASSERT_TRUE(result.Snapshot);
    ASSERT_FALSE(result.Stale);
    EXPECT_TRUE(result.Snapshot->ReferencesChecked());
    const bool deleted = state == RegistryFixtureState::kDeleted;
    const bool invalid = state == RegistryFixtureState::kInvalidOverride;
    // wall-data.bin 是 glTF 按需输入，存在于文件索引。
    EXPECT_EQ(result.Statistics.FileCount, deleted ? 9U : 11U);
    EXPECT_EQ(result.Statistics.SourceCount, deleted ? 7U : 8U);
    EXPECT_EQ(result.Statistics.ProductCount, deleted ? 6U : 7U);
    EXPECT_EQ(result.Statistics.IssueCount, (deleted || invalid) ? 1U : 0U);
    EXPECT_TRUE(result.GlobalIssues.empty());
    EXPECT_EQ(result.Issues, result.LocalIssues);
    if (deleted || invalid)
    {
        ASSERT_EQ(result.Issues.size(), 1U);
        const auto& issue = result.Issues.front();
        EXPECT_EQ(issue.Category,
                  deleted ? AssetIssueCategory::kUnresolvedReference : AssetIssueCategory::kReferenceKindMismatch);
        EXPECT_EQ(issue.Key, deleted ? "/Game/materials/tile.material" : "/Game/scenes/origin.scene");
        EXPECT_EQ(issue.Location, deleted ? "/baseColorTexture" : "/overrides/0/original/json");
        const auto* identity = std::get_if<ProductId>(&issue.RelatedIdentity);
        ASSERT_NE(identity, nullptr);
        EXPECT_EQ(*identity, (ProductId{.Asset = {.Low = deleted ? 0x5001U : 0x5000U}}));
        EXPECT_EQ(issue.Reason, deleted ? "找不到已启用的挂载目标或可用的外部产品声明" : "目标 Kind 与字段要求不符");
    }
    else
    {
        EXPECT_TRUE(result.Issues.empty());
    }
    ASSERT_NO_FATAL_FAILURE(ExpectRegistryFiles(*result.Snapshot, state));
    ASSERT_NO_FATAL_FAILURE(ExpectRegistrySources(*result.Snapshot, state));
    ExpectRegistryEdges(*result.Snapshot, state);
}

template <typename Inspect>
void ExerciseRegistryFixture(const fs::path& root, Inspect inspect)
{
    ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(root));
    ASSERT_NO_FATAL_FAILURE(inspect(RegistryFixtureState::kOriginal));

    std::error_code error;
    fs::rename(root / "Meshes", root / "Moved", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(inspect(RegistryFixtureState::kMoved));

    EXPECT_TRUE(fs::remove(root / "Textures/tile.png", error));
    ASSERT_FALSE(error) << error.message();
    EXPECT_TRUE(fs::remove(root / "Textures/tile.png.meta", error));
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(inspect(RegistryFixtureState::kDeleted));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Textures/tile.png", "TTTT"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Textures/tile.png.meta", kOriginTileMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        root / "Scenes/origin.scene",
        ReplaceFixtureValue(kOriginScene, "00000000000000000000000000006001", "00000000000000000000000000005000")));
    ASSERT_NO_FATAL_FAILURE(inspect(RegistryFixtureState::kInvalidOverride));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Scenes/origin.scene", kOriginScene));
    ASSERT_NO_FATAL_FAILURE(inspect(RegistryFixtureState::kRestored));
}
} // namespace pg::asset_tools::test
