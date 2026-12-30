#include "../Asset/RenderFixture.h"
#include "ProjectHost.h"
#include "StageStartup.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <InputModule.h>
#include <ModuleError.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <SceneAsset.h>
#include <ScopeAccess.h>

#include "Deployment/Catalog.h"
#include "Deployment/CatalogSet.h"
#include "Deployment/Entry.h"
#include "Deployment/FileSource.h"
#include <ContentSha256.h>
#include <InputAssets.h>
#include <InputManifest.h>
#include <InputMapping.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace pg::project::test
{
namespace
{
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;
using namespace deployment;

const Identity kIdentity{.ProjectId = "52000000000000000000000000000001", .Target = "windows-x64-release"};
constexpr input::MappingId kGame{{1}};
constexpr input::MappingId kOverlay{{2}};
constexpr std::string_view kGameId = "01000000000000000000000000000000";
constexpr std::string_view kOverlayId = "02000000000000000000000000000000";
constexpr std::string_view kSceneId = "03000000000000000000000000000000";
constexpr std::string_view kMeshId = "04000000000000000000000000000000";
constexpr std::string_view kMaterialId = "05000000000000000000000000000000";
constexpr std::string_view kTextureId = "06000000000000000000000000000000";
constexpr std::string_view kGameMember = "Input/01000000000000000000000000000000.input.recipe";
constexpr std::string_view kOverlayMember = "Input/02000000000000000000000000000000.input.recipe";
constexpr std::string_view kSceneMember = "Scenes/game.scene.recipe";
constexpr std::string_view kMeshMember = "Meshes/cube.bin";
constexpr std::string_view kMaterialMember = "Materials/base.material.recipe";
constexpr std::string_view kTextureMember = "Textures/albedo.tex";
constexpr std::string_view kProjectDir = "CompiledAssets/Domains/0/";
constexpr std::string_view kPluginDir = "CompiledAssets/Domains/1/";

[[nodiscard]] Bytes ToBytes(std::string_view text)
{
    const auto bytes = std::as_bytes(std::span{text});
    return {bytes.begin(), bytes.end()};
}

[[nodiscard]] std::string Digest(std::span<const std::byte> bytes)
{
    std::string text;
    for (const auto byte : asset::ContentSha256(bytes))
    {
        std::format_to(std::back_inserter(text), "{:02x}", std::to_integer<unsigned>(byte));
    }
    return text;
}

[[nodiscard]] std::string Fixture(std::string_view name)
{
    std::ifstream stream{fs::path{PG_INPUT_PARITY_ROOT} / "CompiledAssets" / name, std::ios::binary};
    return {std::istreambuf_iterator<char>{stream}, {}};
}

[[nodiscard]] Json Product(std::string_view id, std::string_view kind, std::string_view format, std::string_view member,
                           std::string_view key, Json dependencies = Json::array())
{
    return {
        {"asset", id},          {"subId", 0},       {"kind", kind}, {"encoding", format},
        {"encodingVersion", 1}, {"member", member}, {"key", key},   {"dependencies", std::move(dependencies)},
    };
}

[[nodiscard]] Json Edge(std::string_view id, std::string_view kind, bool soft)
{
    return {
        {"asset", id},         {"subId", 0},         {"kind", kind}, {"load", soft ? "Soft" : "Hard"},
        {"location", "Local"}, {"scope", "Runtime"},
    };
}

[[nodiscard]] Bytes Cbor(const Json& value)
{
    const auto wire = Json::to_cbor(value);
    const auto bytes = std::as_bytes(std::span{wire});
    return {bytes.begin(), bytes.end()};
}

class StageStartup : public testing::Test
{
protected:
    void SetUp() override
    {
        Index = Json::parse(Fixture(kInputIndexName), nullptr, false);
        ASSERT_TRUE(Index.is_object());
        Index.at("initialMappings").at(0).at("priority") = -2;
        Put(kProjectDir, kGameMember, ToBytes(Fixture(kGameMember)));
        Put(kPluginDir, kOverlayMember, ToBytes(Fixture(kOverlayMember)));
        ASSERT_FALSE(Get(kProjectDir, kGameMember).empty());
        ASSERT_FALSE(Get(kPluginDir, kOverlayMember).empty());
    }

    void Put(std::string_view directory, std::string_view member, Bytes bytes)
    {
        Files[std::string{directory} + std::string{member}] = std::move(bytes);
    }

    [[nodiscard]] const Bytes& Get(std::string_view directory, std::string_view member) const
    {
        return Files.at(std::string{directory} + std::string{member});
    }

    void StoreCatalog(Entry& entry, std::string_view owner, std::string_view provider, std::string_view directory,
                      Json products, std::vector<std::string_view> members)
    {
        std::ranges::sort(members);
        Json rows = Json::array();
        for (const auto member : members)
        {
            const auto& bytes = Get(directory, member);
            rows.push_back({{"name", member}, {"size", bytes.size()}, {"sha256", Digest(bytes)}, {"storage", "file"}});
        }
        auto catalog = ToBytes(Json{
            {"version", 1},
            {"projectId", kIdentity.ProjectId},
            {"target", kIdentity.Target},
            {"owner", owner},
            {"products", std::move(products)},
            {
                "members",
                std::move(rows),
            },
        }
                                   .dump());
        entry.Install.Owners.emplace(owner, OwnerBinding{.Provider = std::string{provider}, .Dependencies = {}});
        entry.Catalogs.push_back({
            .Owner = std::string{owner},
            .Provider = std::string{provider},
            .Path = CatalogPath(entry.Catalogs.size(), 2),
            .Size = catalog.size(),
            .Sha256 = Digest(catalog),
        });
        Put(directory, kCatalogName, std::move(catalog));
    }

    void Publish(bool includeMappings, bool includeScene = false, bool includeMaterialEdge = true)
    {
        Entry entry{};
        entry.Identity = kIdentity;
        entry.Root = kBundleRoot;
        entry.Startup = Settings;
        Json project = Json::array();
        Json plugin = Json::array();
        std::vector<std::string_view> projectMembers;
        std::vector<std::string_view> pluginMembers;
        if (includeMappings)
        {
            Put(kProjectDir, kInputIndexName, ToBytes(Index.dump()));
            project.push_back(Product(kGameId, "InputMapping", "input-recipe", kGameMember, "/Project/game.input"));
            plugin.push_back(Product(kOverlayId, "InputMapping", "input-recipe", kOverlayMember,
                                     "/Plugins/example.overlay/overlay.input"));
            projectMembers = {kInputIndexName, kGameMember};
            pluginMembers = {kOverlayMember};
        }
        if (includeScene)
        {
            auto edges = Json::array({Edge(kMeshId, "Mesh", SoftResources && !HardMesh)});
            edges.at(0).at("subId") = MeshSubId;
            if (includeMaterialEdge)
            {
                edges.push_back(Edge(kMaterialId, "Material", SoftResources));
            }
            project.push_back(
                Product(kSceneId, "Scene", "scene-recipe", kSceneMember, "/Game/scenes/game.scene", edges));
            plugin.push_back(
                Product(kMeshId, "Mesh", "geometry-tf", kMeshMember, "/Plugins/example.overlay/meshes/cube.gltf"));
            plugin.back().at("subId") = MeshSubId;
            if (MeshSubId != 0)
            {
                plugin.back().erase("key");
            }
            plugin.push_back(Product(kMaterialId, "Material", "material-recipe", kMaterialMember,
                                     "/Materials/base.material",
                                     Json::array({Edge(kTextureId, "Texture", SoftResources)})));
            plugin.push_back(
                Product(kTextureId, "Texture", "dds", kTextureMember, "/Plugins/example.overlay/textures/albedo.png"));
            projectMembers.push_back(kSceneMember);
            pluginMembers.append_range(std::array{kMeshMember, kMaterialMember, kTextureMember});
        }
        StoreCatalog(entry, "Project", "Project", kProjectDir, std::move(project), std::move(projectMembers));
        StoreCatalog(entry, "ProjectPlugin/example.overlay", "example.overlay", kPluginDir, std::move(plugin),
                     std::move(pluginMembers));
        auto bytes = EncodeEntry(entry);
        ASSERT_TRUE(bytes) << bytes.error().Field << ' ' << bytes.error().Member;
        Files["current.json"] = std::move(*bytes);
    }

    [[nodiscard]] Checked<DeploymentView> Open()
    {
        return OpenDeployment(Source{[this](std::string_view name, std::uint64_t limit) -> Checked<Bytes>
                                     {
                                         ++Reads[std::string{name}];
                                         const auto found = Files.find(name);
                                         if (found == Files.end() || found->second.size() > limit)
                                         {
                                             return std::unexpected(DeploymentError{
                                                 .Code = DeploymentErrorCode::kPath,
                                                 .Field = "source",
                                                 .Member = std::string{name},
                                             });
                                         }
                                         return found->second;
                                     }},
                              kIdentity, Layout::kBundle);
    }

    enum class SceneCase : std::uint8_t
    {
        kDefault,
        kReordered,
        kWrongRoot,
        kWrongType,
        kValue,
    };
    void StoreScene(SceneCase shape = SceneCase::kDefault)
    {
        const scene::AssetId id{.High = 0x0300000000000000};
        scene::SceneRecipe recipe{
            .Instances =
                {
                    {
                        .Placement = {},
                        .Asset = id,
                        .Anchor = {},
                        .Nodes =
                            {
                                {
                                    .Key = {.Placements = {}, .Node = {.Low = 1}},
                                    .SourceAsset = id,
                                    .Name = "Mesh",
                                    .Parent = {},
                                    .Components =
                                        {
                                            {
                                                .Id = scene::kSceneRenderableComponent,
                                                .Fields =
                                                    {
                                                        {
                                                            .Id = scene::kSceneMeshField,
                                                            .Type = scene::kSceneResourceKeyType,
                                                            .Data = scene::ResourceKey{.Value = "0"},
                                                        },
                                                        {
                                                            .Id = scene::kSceneMaterialField,
                                                            .Type = scene::kSceneResourceKeyType,
                                                            .Data = scene::ResourceKey{.Value = "1"},
                                                        },
                                                    },
                                            },
                                        },
                                },
                            },
                    },
                },
            .Dependencies = {},
        };
        auto& fields = recipe.Instances.front().Nodes.front().Components.front().Fields;
        if (shape == SceneCase::kWrongType)
        {
            fields.front().Type = scene::kSceneAffineType;
        }
        if (shape == SceneCase::kValue)
        {
            fields.back().Data = std::string{"1"};
        }
        if (shape == SceneCase::kWrongRoot || shape == SceneCase::kReordered)
        {
            constexpr scene::AssetId kOther{.Low = 2};
            recipe.Instances.front().Placement.push_back({.Low = 1});
            recipe.Instances.front().Asset = shape == SceneCase::kReordered ? kOther : id;
            recipe.Instances.emplace_back().Asset = shape == SceneCase::kReordered ? id : kOther;
        }
        const auto ordinary = scene::EncodeRecipe(recipe);
        ASSERT_TRUE(ordinary);
        const auto policy = SoftResources ? 1U : 0U;
        const auto mesh = Json::array({kMeshId, MeshSubId, 6U, HardMesh ? 0U : policy, 0U, 0U});
        const auto material = Json::array({kMaterialId, 0U, 4U, policy, 0U, 0U});
        const auto texture = Json::array({kTextureId, 0U, 7U, policy, 0U, 0U});
        auto rows = Json::array({mesh});
        if (shape != SceneCase::kValue)
        {
            rows.push_back(material);
        }
        Put(kProjectDir, kSceneMember, Cbor(Json::array({"PGSCENE", 1U, *ordinary, rows})));
        Put(kPluginDir, kMaterialMember, Cbor(Json::array({"PGMATERIAL", 1U, kMaterialId, texture})));
        Put(kPluginDir, kMeshMember, ToBytes(asset::test::Triangle()));
        Put(kPluginDir, kTextureMember, ToBytes("texture"));
    }

    // GoogleTest 派生用例直接使用各自的夹具状态。
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    Startup Settings{
        .Window = {.Title = "Stage fixture"},
        .Mappings = {kOverlay, kGame},
        .InitialMappings = {{.Id = kGame, .Priority = -2}},
    };
    bool SoftResources{};
    bool HardMesh{};
    unsigned MeshSubId{};
    Json Index;
    std::map<std::string, Bytes, std::less<>> Files;
    std::map<std::string, unsigned, std::less<>> Reads;
    std::string Diagnostic;
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)
};

TEST_F(StageStartup, HandwrittenGameKeys)
{
    Entry entry{};
    entry.Identity = kIdentity;
    entry.Root = kBundleRoot;
    entry.Startup.Window = Settings.Window;
    Put(kProjectDir, kMeshMember, ToBytes(asset::test::Triangle()));
    Put(kProjectDir, kTextureMember, ToBytes("pixels"));
    const auto mesh = Product(kMeshId, "Mesh", "geometry-tf", kMeshMember, "/Game/meshes/right-panel.gltf");
    const auto texture = Product(kTextureId, "Texture", "dds", kTextureMember, "/Game/textures/tile.png");
    StoreCatalog(entry, "Project", "Project", kProjectDir, Json::array({mesh, texture}), {kMeshMember, kTextureMember});
    StoreCatalog(entry, "ProjectPlugin/example.overlay", "example.overlay", kPluginDir, Json::array(), {});
    auto bytes = EncodeEntry(entry);
    ASSERT_TRUE(bytes);
    Files["current.json"] = std::move(*bytes);
    auto view = Open();
    ASSERT_TRUE(view) << view.error().Field;
    const auto loaded = ReadStageStartup(std::move(*view), "retained-scene", Diagnostic);
    ASSERT_TRUE(loaded) << Diagnostic;
    EXPECT_FALSE(loaded->Recipe);
    EXPECT_TRUE(loaded->AssetFiles.contains("Meshes/right-panel.gltf"));
    EXPECT_TRUE(loaded->AssetFiles.contains("Textures/tile.png"));
    EXPECT_FALSE(loaded->AssetFiles.contains("Meshes/RIGHT-PANEL.gltf"));
    EXPECT_FALSE(loaded->AssetFiles.contains("Textures/Tile.png"));

    entry.Install.Owners.clear();
    entry.Catalogs.clear();
    Put(kPluginDir, kMeshMember, ToBytes(asset::test::Triangle()));
    const auto duplicate = Product(kMaterialId, "Mesh", "geometry-tf", kMeshMember, "/Game/Meshes/right-panel.gltf");
    StoreCatalog(entry, "Project", "Project", kProjectDir, Json::array({mesh}), {kMeshMember});
    StoreCatalog(entry, "ProjectPlugin/example.overlay", "example.overlay", kPluginDir, Json::array({duplicate}),
                 {kMeshMember});
    bytes = EncodeEntry(entry);
    ASSERT_TRUE(bytes);
    Files["current.json"] = std::move(*bytes);
    EXPECT_FALSE(Open());
}

TEST_F(StageStartup, SharedSessionReadsIndexOnceAndRollsBack)
{
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    engine::EngineHost host;
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    const auto launch = [&] -> Result<StageSession>
    {
        auto view = Open();
        if (!view)
        {
            ADD_FAILURE() << view.error().Field;
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        Reads.clear();
        return StartStageSession(host, std::move(*view), {}, {}, Diagnostic);
    };
    const auto indexPath = std::string{kProjectDir} + std::string{kInputIndexName};
    const auto overlayPath = std::string{kPluginDir} + std::string{kOverlayMember};
    const auto gamePath = std::string{kProjectDir} + std::string{kGameMember};
    const auto valid = Index;
    Index = Json::object();
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    EXPECT_FALSE(launch());
    EXPECT_NE(Diagnostic.find(kInputIndexName), std::string::npos) << Diagnostic;
    EXPECT_NE(Diagnostic.find("Invalid input index structure or version"), std::string::npos) << Diagnostic;
    Index = valid;
    Index.at("initialMappings").at(0).at("priority") = 0;
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    EXPECT_FALSE(launch());
    EXPECT_EQ(Reads.size(), 1U);
    EXPECT_EQ(Reads.at(indexPath), 1U);
    Index.at("initialMappings").at(0).at("priority") = -2;
    Put(kPluginDir, kOverlayMember, Get(kProjectDir, kGameMember));
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    EXPECT_FALSE(launch());
    EXPECT_NE(Diagnostic.find(kOverlayMember), std::string::npos) << Diagnostic;
    EXPECT_EQ(Reads.at(overlayPath), 1U);
    EXPECT_FALSE(Reads.contains(gamePath));

    Put(kPluginDir, kOverlayMember, ToBytes(Fixture(kOverlayMember)));
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    {
        auto session = launch();
        ASSERT_TRUE(session) << Diagnostic;
        ASSERT_EQ(session->Loaded.MappingHandles.size(), 2U);
        EXPECT_EQ(session->Loaded.Mappings.Mappings.front().Id, kOverlay);
        EXPECT_EQ(session->Loaded.Mappings.InitialMappings.front().Priority, -2);
        EXPECT_FALSE(session->Loaded.Recipe);
        EXPECT_EQ(session->AssetRoot, kBundleRoot);
        const auto again = LoadStageStartup(*session->Assets, Settings, "unknown", Diagnostic);
        ASSERT_TRUE(again) << Diagnostic;
        const auto stats = session->Assets->Manager().Inspect();
        EXPECT_EQ(stats.Decodes, 2U);
        EXPECT_EQ(stats.External, 4U);
        EXPECT_EQ(Reads.at(indexPath), 1U);
        EXPECT_EQ(Reads.at(overlayPath), 1U);
        EXPECT_EQ(Reads.at(gamePath), 1U);
    }

    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    ASSERT_NO_FATAL_FAILURE(Publish(false));
    {
        const auto empty = launch();
        ASSERT_TRUE(empty) << Diagnostic;
        EXPECT_TRUE(Reads.empty());
        EXPECT_EQ(empty->Assets->Manager().Inspect().Decodes, 0U);
    }
    ASSERT_TRUE(CloseProjectHost(host));
}

TEST_F(StageStartup, AllMappings)
{
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    auto view = Open();
    ASSERT_TRUE(view) << view.error().Field << ' ' << view.error().Member;
    const auto loaded = ReadStageStartup(std::move(*view), {}, Diagnostic);
    ASSERT_TRUE(loaded) << Diagnostic;
    std::vector<input::MappingId> loadedIds;
    std::ranges::transform(loaded->Mappings.Mappings, std::back_inserter(loadedIds), &input::MappingContext::Id);
    std::vector<input::MappingId> initialIds;
    std::ranges::transform(loaded->Mappings.InitialMappings, std::back_inserter(initialIds),
                           &input::MappingActivation::Id);
    const auto& selectedIds = Settings.Mappings;
    const std::vector originalOrder{kGame};
    EXPECT_EQ(loadedIds, selectedIds);
    EXPECT_EQ(initialIds, originalOrder);
    ASSERT_EQ(loaded->Mappings.InitialMappings.size(), 1U);
    const auto initialPriority = loaded->Mappings.InitialMappings.front().Priority;
    EXPECT_EQ(initialPriority, -2);
    EXPECT_EQ(loaded->Window, Settings.Window);

    Put(kPluginDir, kOverlayMember, Get(kProjectDir, kGameMember));
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    view = Open();
    ASSERT_TRUE(view);
    const auto inactiveRecipeMismatch = ReadStageStartup(std::move(*view), {}, Diagnostic);
    EXPECT_FALSE(inactiveRecipeMismatch);
    EXPECT_NE(Diagnostic.find("recipe digest mismatch"), std::string::npos) << Diagnostic;

    Index.at("entries").at(1).at("digest") = Index.at("entries").at(0).at("digest");
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    view = Open();
    ASSERT_TRUE(view);
    EXPECT_FALSE(ReadStageStartup(std::move(*view), {}, Diagnostic));
    EXPECT_NE(Diagnostic.find(kOverlayMember), std::string::npos) << Diagnostic;
    EXPECT_EQ(Diagnostic.find("recipe digest mismatch"), std::string::npos) << Diagnostic;
}

TEST_F(StageStartup, ReorderedActivation)
{
    Settings.InitialMappings.push_back({.Id = kOverlay, .Priority = 4});
    Index.at("initialMappings").push_back({{"id", kOverlayId}, {"priority", 4}});
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    auto view = Open();
    ASSERT_TRUE(view);
    const auto ordered = ReadStageStartup(std::move(*view), {}, Diagnostic);
    ASSERT_TRUE(ordered) << Diagnostic;
    ASSERT_EQ(ordered->Mappings.InitialMappings.size(), 2U);
    EXPECT_EQ(ordered->Mappings.InitialMappings.at(0).Id, kGame);
    EXPECT_EQ(ordered->Mappings.InitialMappings.at(1).Id, kOverlay);

    std::swap(Index.at("initialMappings").at(0), Index.at("initialMappings").at(1));
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    view = Open();
    ASSERT_TRUE(view);
    const auto reorderedActivation = ReadStageStartup(std::move(*view), {}, Diagnostic);
    EXPECT_FALSE(reorderedActivation);
    EXPECT_NE(Diagnostic.find("initial mappings"), std::string::npos) << Diagnostic;
}

TEST_F(StageStartup, DuplicateAndEmptyMappings)
{
    unsigned emptyInputReads{};
    const input::ReadAsset read = [&](std::string_view) -> Result<Bytes>
    {
        ++emptyInputReads;
        return Bytes{};
    };
    EXPECT_TRUE(input::LoadCookedMappings({}, {}, read, Diagnostic));
    EXPECT_EQ(emptyInputReads, 0U);
    const std::array duplicate{kGame, kGame};
    EXPECT_FALSE(input::LoadCookedMappings(duplicate, {}, read, Diagnostic));
    EXPECT_EQ(emptyInputReads, 0U);
    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    ASSERT_NO_FATAL_FAILURE(Publish(false));
    auto view = Open();
    ASSERT_TRUE(view);
    Reads.clear();
    const auto empty = ReadStageStartup(std::move(*view), {}, Diagnostic);
    ASSERT_TRUE(empty) << Diagnostic;
    EXPECT_TRUE(empty->Mappings.Mappings.empty());
    EXPECT_TRUE(Reads.empty());
}

TEST_F(StageStartup, RejectsCatalogMappingsMissingFromStartup)
{
    Put(kPluginDir, kOverlayMember, ToBytes("invalid inactive recipe"));
    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    auto view = Open();
    ASSERT_TRUE(view);
    Reads.clear();
    EXPECT_FALSE(ReadStageStartup(std::move(*view), {}, Diagnostic));
    EXPECT_FALSE(Diagnostic.empty());
    EXPECT_TRUE(Reads.empty());

    Settings.Mappings.push_back(kGame);
    Settings.InitialMappings.push_back({.Id = kGame, .Priority = -2});
    Index.at("entries").erase(1);
    ASSERT_NO_FATAL_FAILURE(Publish(true));
    view = Open();
    ASSERT_TRUE(view);
    Reads.clear();
    EXPECT_FALSE(ReadStageStartup(std::move(*view), {}, Diagnostic));
    EXPECT_FALSE(Diagnostic.empty());
    EXPECT_TRUE(Reads.empty());
}

TEST_F(StageStartup, SoftMaterialIsVerifiedOnlyForForge)
{
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    engine::EngineHost host;
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    SoftResources = true;
    const auto material = std::string{kPluginDir} + std::string{kMaterialMember};
    enum class Case : std::uint8_t
    {
        kValid,
        kMissing,
        kCorrupt,
        kMismatchedTexture,
    };
    for (const auto test : {Case::kValid, Case::kMissing, Case::kCorrupt, Case::kMismatchedTexture})
    {
        SCOPED_TRACE(static_cast<int>(test));
        ASSERT_NO_FATAL_FAILURE(StoreScene());
        if (test == Case::kMismatchedTexture)
        {
            // 先写坏引用再发布，使块摘要正确，必须经 Material Loader 才能检出。
            const auto wrong = Json::array({kMeshId, 0U, 7U, 1U, 0U, 0U});
            Put(kPluginDir, kMaterialMember, Cbor(Json::array({"PGMATERIAL", 1U, kMaterialId, wrong})));
        }
        ASSERT_NO_FATAL_FAILURE(Publish(false, true));
        auto view = Open();
        ASSERT_TRUE(view);
        if (test == Case::kMissing)
        {
            Files.erase(material);
        }
        if (test == Case::kCorrupt)
        {
            Files.at(material).back() ^= std::byte{1};
        }
        Reads.clear();
        auto session = StartStageSession(host, std::move(*view), {}, {}, Diagnostic);
        ASSERT_TRUE(session) << Diagnostic;
        auto& assets = *session->Assets;
        const auto* sceneProduct = assets.Source().FindKey("/Game/scenes/game.scene");
        ASSERT_NE(sceneProduct, nullptr);
        const auto sceneOnly = asset::AssetRef<ecs::SceneAsset>(sceneProduct->Id).LoadSynchronous(assets.Manager());
        ASSERT_TRUE(sceneOnly);
        EXPECT_EQ(assets.Manager().Inspect().Decodes, 1U);
        EXPECT_FALSE(Reads.contains(material));
        const auto game = LoadStageStartup(assets, Settings, "Scenes/game.scene", Diagnostic);
        ASSERT_TRUE(game) << Diagnostic;
        EXPECT_EQ(Reads[material], 0U);
        EXPECT_EQ(assets.Manager().Inspect().Decodes, 1U);
        EXPECT_FALSE(Reads.contains(std::string{kPluginDir} + std::string{kTextureMember}));

        auto legacy = Open();
        ASSERT_TRUE(legacy);
        const auto checked = ReadStageStartup(std::move(*legacy), "Scenes/game.scene", Diagnostic);
        EXPECT_EQ(checked.has_value(), test == Case::kValid);
        if (!checked)
        {
            EXPECT_NE(Diagnostic.find(kMaterialMember), std::string::npos) << Diagnostic;
        }
    }
    ASSERT_TRUE(CloseProjectHost(host));
}

TEST_F(StageStartup, TypedSoftAndHard)
{
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    engine::EngineHost host;
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    SoftResources = true;
    for (const bool hard : {false, true})
    {
        // 内建 GeometryTF 解码器仅接纳主产品，非零 SubId 用未加载的 Soft 引用验证。
        MeshSubId = hard ? 0U : 3U;
        HardMesh = hard;
        ASSERT_NO_FATAL_FAILURE(StoreScene());
        ASSERT_NO_FATAL_FAILURE(Publish(false, true));
        auto view = Open();
        ASSERT_TRUE(view) << view.error().Field;
        Reads.clear();
        const auto session = StartStageSession(host, std::move(*view), "Scenes/game.scene", {}, Diagnostic);
        ASSERT_TRUE(session) << Diagnostic;
        const auto softRenderReads = Reads[std::string{kPluginDir} + std::string{kMaterialMember}] +
                                     Reads[std::string{kPluginDir} + std::string{kTextureMember}];
        EXPECT_EQ(softRenderReads, 0U);
        const auto hardRequiredReads = Reads[std::string{kPluginDir} + std::string{kMeshMember}];
        EXPECT_EQ(hardRequiredReads, hard ? 1U : 0U);
        auto access = renderer::AcquireRenderer(host);
        ASSERT_TRUE(access);
        const auto renderer = access->TryBorrow();
        ASSERT_TRUE(renderer);
        const auto headlessDevices = (*renderer)->OverlayDeviceGeneration();
        EXPECT_EQ(headlessDevices, 0U);
        const auto& recipe = session->Loaded.Recipe;
        if (!recipe)
        {
            FAIL() << "缺少场景";
        }
        EXPECT_FALSE(scene::EncodeRecipe(*recipe));
        const auto& fields = recipe->Instances.front().Nodes.front().Components.front().Fields;
        const auto& mesh = std::get<scene::ResourceKey>(fields.at(0).Data);
        const auto& material = std::get<scene::ResourceKey>(fields.at(1).Data);
        EXPECT_TRUE(mesh.Value.empty());
        EXPECT_TRUE(material.Value.empty());
        if (!mesh.Product || !material.Product)
        {
            FAIL() << "场景丢失产品身份";
        }
        const auto& meshProduct = *mesh.Product;
        EXPECT_EQ(meshProduct.SubId, hard ? 0U : 3U);
        EXPECT_EQ(meshProduct.Asset, asset::test::Id(4).Asset.Bytes);
        EXPECT_EQ(meshProduct.Kind, "Mesh");
        EXPECT_EQ(meshProduct.Load, hard ? scene::ResourceLoad::kHard : scene::ResourceLoad::kSoft);
        EXPECT_EQ(meshProduct.Location, scene::ResourceLocation::kLocal);
        EXPECT_EQ(material.Product->Kind, "Material");
        EXPECT_EQ(material.Product->Asset, asset::test::Id(5).Asset.Bytes);
        EXPECT_EQ(material.Product->Load, scene::ResourceLoad::kSoft);
    }
    ASSERT_TRUE(CloseProjectHost(host));
}

TEST_F(StageStartup, RefreshPreservesMappingsAndSelectedScene)
{
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
    });
    engine::EngineHost host;
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    SoftResources = true;
    ASSERT_NO_FATAL_FAILURE(StoreScene());
    ASSERT_NO_FATAL_FAILURE(Publish(true, true));
    {
        auto view = Open();
        ASSERT_TRUE(view) << view.error().Field;
        auto session = StartStageSession(host, std::move(*view), "Scenes/game.scene", {}, Diagnostic);
        ASSERT_TRUE(session) << Diagnostic;
        const auto first = session->View;
        auto offThread = Open();
        ASSERT_TRUE(offThread);
        const auto readsBefore = Reads;
        std::jthread([&] { EXPECT_FALSE(session->Refresh(std::move(*offThread), asset::UpdateReason::kRefresh)); })
            .join();
        EXPECT_EQ(Reads, readsBefore);
        const auto refresh = [&](bool accept)
        {
            auto next = Open();
            ASSERT_TRUE(next) << next.error().Field;
            EXPECT_EQ(session->Refresh(std::move(*next), asset::UpdateReason::kMigration).has_value(), accept);
            EXPECT_EQ(session->View == first, !accept);
            EXPECT_EQ(session->Loaded.Scene.Revision(), 1U);
            EXPECT_EQ(session->Loaded.MappingHandles.front().Revision(), 1U);
            EXPECT_EQ(session->Loaded.Mappings.InitialMappings.front().Priority, -2);
        };
        Index.at("initialMappings").at(0).at("priority") = 0;
        ASSERT_NO_FATAL_FAILURE(Publish(true, true));
        ASSERT_NO_FATAL_FAILURE(refresh(false));
        Index.at("initialMappings").at(0).at("priority") = -2;
        ASSERT_NO_FATAL_FAILURE(Publish(true, false));
        ASSERT_NO_FATAL_FAILURE(refresh(false));
        ASSERT_NO_FATAL_FAILURE(StoreScene(SceneCase::kReordered));
        ASSERT_NO_FATAL_FAILURE(Publish(true, true));
        ASSERT_NO_FATAL_FAILURE(refresh(false));
        ASSERT_NO_FATAL_FAILURE(StoreScene());
        ASSERT_NO_FATAL_FAILURE(Publish(true, true));
        ASSERT_NO_FATAL_FAILURE(refresh(true));
    }
    ASSERT_TRUE(CloseProjectHost(host));
}

TEST_F(StageStartup, SceneSelection)
{
    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    ASSERT_NO_FATAL_FAILURE(StoreScene());
    ASSERT_NO_FATAL_FAILURE(Publish(false, true));
    auto view = Open();
    ASSERT_TRUE(view) << view.error().Field << ' ' << view.error().Member;
    const auto loaded = ReadStageStartup(std::move(*view), "Scenes/game.scene", Diagnostic);
    ASSERT_TRUE(loaded) << Diagnostic;
    const auto& found = *loaded;
    EXPECT_TRUE(found.Recipe.has_value());
    if (!found.Recipe)
    {
        return;
    }
    EXPECT_EQ(found.AssetRoot, kBundleRoot);
    EXPECT_EQ(found.AssetFiles.at("scenes/game.scene"), "Domains/0/Scenes/game.scene.recipe");
    EXPECT_EQ(found.AssetFiles.at("/Game/scenes/game.scene"), "Domains/0/Scenes/game.scene.recipe");
    EXPECT_TRUE(found.AssetFiles.contains("scenes/game.scene.json"));
    EXPECT_EQ(found.AssetFiles.at("/Plugins/example.overlay/meshes/cube.gltf"), "Domains/1/Meshes/cube.bin");
    EXPECT_EQ(found.AssetFiles.at("/Plugins/example.overlay/textures/albedo.png"), "Domains/1/Textures/albedo.tex");
    const auto& fields = found.Recipe.value().Instances.at(0).Nodes.at(0).Components.at(0).Fields;
    EXPECT_EQ(std::get<scene::ResourceKey>(fields.at(0).Data).Value, "/Plugins/example.overlay/meshes/cube.gltf");
    EXPECT_EQ(std::get<scene::ResourceKey>(fields.at(1).Data).Value, "/Plugins/example.overlay/textures/albedo.png");

    view = Open();
    ASSERT_TRUE(view);
    const auto legacy = ReadStageStartup(std::move(*view), "Scenes/game.scene.json", Diagnostic);
    ASSERT_TRUE(legacy) << Diagnostic;
    EXPECT_EQ(legacy->Recipe, found.Recipe);

    view = Open();
    ASSERT_TRUE(view);
    const auto absent = ReadStageStartup(std::move(*view), "unknown", Diagnostic);
    ASSERT_TRUE(absent) << Diagnostic;
    const auto& unknown = *absent;
    EXPECT_FALSE(unknown.Recipe.has_value());

    Put(kProjectDir, kSceneMember, ToBytes("bad scene"));
    Reads.clear();
    view = Open();
    ASSERT_TRUE(view);
    EXPECT_FALSE(ReadStageStartup(std::move(*view), "Scenes/game.scene.json", Diagnostic));
    EXPECT_NE(Diagnostic.find(kSceneMember), std::string::npos) << Diagnostic;
    const auto legacyReadsOnCorruption = Reads["CompiledAssets/Scenes/game.scene.recipe"];
    EXPECT_EQ(legacyReadsOnCorruption, 0U);
}

TEST_F(StageStartup, SceneRootAndBuiltinResourceFields)
{
    Settings.Mappings.clear();
    Settings.InitialMappings.clear();
    for (const auto shape : {SceneCase::kReordered, SceneCase::kWrongRoot, SceneCase::kWrongType, SceneCase::kValue})
    {
        SCOPED_TRACE(static_cast<int>(shape));
        ASSERT_NO_FATAL_FAILURE(StoreScene(shape));
        ASSERT_NO_FATAL_FAILURE(Publish(false, true, shape != SceneCase::kValue));
        auto view = Open();
        ASSERT_TRUE(view);
        const auto loaded = ReadStageStartup(std::move(*view), "Scenes/game.scene", Diagnostic);
        EXPECT_EQ(loaded.has_value(), shape == SceneCase::kReordered) << Diagnostic;
    }
}

TEST_F(StageStartup, LegacyManifest)
{
    input::InputManifest manifest{
        .Mappings = {{.Id = kOverlay, .Path = "overlay.input.json"}, {.Id = kGame, .Path = "game.input.json"}},
        .InitialMappings = {{.Id = kGame, .Priority = 0}},
    };
    unsigned reads{};
    const input::ReadAsset read = [&](std::string_view path) -> Result<Bytes>
    {
        ++reads;
        return ToBytes(Fixture(path));
    };
    const auto legacy = input::LoadRecipes(manifest, read, Diagnostic);
    ASSERT_TRUE(legacy) << Diagnostic;
    EXPECT_EQ(reads, 3U);
    EXPECT_EQ(legacy->Mappings.front().Id, kOverlay);
    manifest.Mappings.front().Path = std::string{kOverlayMember};
    EXPECT_FALSE(input::LoadRecipes(manifest, read, Diagnostic));
    EXPECT_EQ(reads, 3U);
    EXPECT_NE(Diagnostic.find("Invalid relative input source path"), std::string::npos) << Diagnostic;
}
} // namespace
} // namespace pg::project::test
