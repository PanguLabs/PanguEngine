#pragma once
#include "../Support/AssetRegistryFixture.h"
#include "AssetFixture.h"
#include "EditorStage.h"
#include "ProjectHost.h"
#include "RenderFixture.h"
#include "RenderSceneStore.h"
#include "RenderWorldFixture.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetIdentity.h>
#include <AssetInspector.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetPath.h>
#include <AssetRef.h>
#include <AssetUpdate.h>
#include <AuthorProject.h>
#include <EcsModule.h>
#include <EditorAssetAccess.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <InputModule.h>
#include <ModuleDescriptor.h>
#include <PlaySnapshot.h>
#include <PreviewBuildQueue.h>
#include <RegistrationContext.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace fs = std::filesystem;
inline constexpr std::string_view kTile = "08000000000000000000000000000000";
inline constexpr std::string_view kSoft = "09000000000000000000000000000000";
inline constexpr std::string_view kPreviousTexture = "0a000000000000000000000000000000";

inline asset_tools::ProductId Key(std::string_view id) { return {.Asset = *asset_tools::ParseAssetId(id)}; }

inline void Write(const fs::path& file, std::string_view bytes)
{
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    ASSERT_FALSE(error);
    std::ofstream out(file, std::ios::binary);
    ASSERT_TRUE(out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));
}

inline editor::PreviewResult Publish(unsigned attempt, bool broken = false, bool render = false, bool allBroken = false,
                                     unsigned pixel = 0, std::string_view indexPurpose = {})
{
    Bundle files;
    files.Entry.Catalogs.clear();
    files.Entry.Install = {};
    editor::PreviewResult result;
    result.Stamp = {
        .Session = 1,
        .Revision = 5,
        .Attempt = attempt,
        .Fingerprint = Digest("inputs"),
        .Batch = std::format("{:032x}", attempt),
        .Target = kIdentity.Target,
    };
    result.ProjectId = *asset_tools::ParseAssetId(kIdentity.ProjectId);
    const auto root = fs::current_path() / "Stage/Batches" / result.Stamp.Batch;
    result.Payload = root / "Payload";
    auto members = Json::array();
    auto products = Json::array();
    auto tasks = Json::array();
    const auto add = [&](std::string_view id, std::string_view kind, std::string_view encoding, std::string_view member,
                         const std::string& bytes, Json edges = Json::array())
    {
        products.push_back({
            {"asset", id},
            {"subId", 0},
            {"kind", kind},
            {"encoding", encoding},
            {"encodingVersion", 1},
            {"member", member},
            {"dependencies", std::move(edges)},
        });
        members.push_back(Member(member, bytes));
        const auto hash = Digest(bytes);
        const auto input = Digest(hash);
        tasks.push_back(
            Json::array({Json::array({"Project", member, kind, "file", bytes.size(), hash, id, 0U}), input, true}));
        result.Products.emplace(Key(id), editor::PreviewProduct{.InputHash = input, .ContentHash = hash});
        Write(result.Payload / "CompiledAssets" / member, bytes);
    };
    if (render)
    {
        auto mesh = Triangle();
        if (attempt > 2)
        {
            Word(mesh, 816, 0x40000000);
        }
        add(kMesh, "Mesh", "geometry-tf", "Mesh.bin", mesh);
        auto previous = Dds();
        previous.at(148) = static_cast<char>(attempt);
        add(kPreviousTexture, "Texture", "dds", "Previous.tex", previous);
    }
    if (attempt > 1)
    {
        add(kMaterial, "Material", "material-recipe", "Material.recipe",
            Cbor({"PGMATERIAL", 1U, kMaterial, {kTile, 0U, 7U, 0U, 0U, 0U}}),
            Json::array({Edge(kTile, "Texture", true)}));
        const auto target = render && attempt == 2 ? kPreviousTexture : kTile;
        add(kSoft, "Material", "material-recipe", "Soft.recipe",
            Cbor({"PGMATERIAL", 1U, kSoft, {target, 0U, 7U, 1U, 0U, 0U}}),
            Json::array({Edge(target, "Texture", false)}));
    }
    auto tile = Dds();
    tile.at(148) = static_cast<char>(pixel != 0 ? pixel : attempt);
    if (broken)
    {
        tile.front() = '!';
    }
    add(kTile, "Texture", "dds", "Tile.tex", tile);
    auto wall = Dds();
    wall.at(148) = static_cast<char>(attempt);
    if (allBroken)
    {
        wall.front() = '!';
    }
    add(kTexture, "Texture", "dds", "Wall.tex", wall);
    std::ranges::sort(members.get_ref<Json::array_t&>(),
                      [](const auto& left, const auto& right) { return left.at("name") < right.at("name"); });
    std::ranges::sort(products.get_ref<Json::array_t&>(),
                      [](const auto& left, const auto& right) { return left.at("asset") < right.at("asset"); });
    files.AddCatalog("Project", "Catalog.json", products, members);
    const auto view = files.Open();
    EXPECT_TRUE(view);
    const auto writeMember = [&](const char* name)
    {
        const auto& bytes = files.Pack->Files.at(name);
        std::string text(bytes.size(), '\0');
        std::memcpy(text.data(), bytes.data(), bytes.size());
        Write(result.Payload / name, text);
        return text;
    };
    const auto entry = writeMember("Current.json");
    writeMember("CompiledAssets/Catalog.json");
    if (!indexPurpose.empty())
    {
        tasks.push_back(Json::array({
            Json::array({2U, "game", "Input/Index.json", indexPurpose, 2U, Digest("{}")}),
            Digest("input-index"),
        }));
    }
    const auto evidence = Json{{"tasks", tasks}}.dump();
    Write(root / "inputs.json", evidence);
    result.InputManifestHash = Digest(evidence);
    result.CatalogHash = files.Entry.Catalogs.front().Sha256;
    const auto manifest =
        Json{
            {"version", 1},
            {"projectId", kIdentity.ProjectId},
            {"target", kIdentity.Target},
            {"batch", result.Stamp.Batch},
            {"layout", "bundle"},
            {"strategy", "development"},
            {"payload", asset_tools::AssetPathUtf8(result.Payload)},
            {"entry", Json::parse(entry, nullptr, false)},
            {"catalogSetHash", result.CatalogHash},
            {"inputManifestHash", result.InputManifestHash},
        }
            .dump();
    result.ManifestHash = Digest(manifest);
    Write(root / "deployment.json", manifest);
    return result;
}

struct Observation
{
    unsigned Opens{};
    std::size_t ClosedHolders{};
};

inline Observation& Observed()
{
    static thread_local Observation stats;
    return stats;
}

inline const module::ModuleDefinition* QueryObserver() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xa1}}},
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "EditorStage",
                .BuildIdentity = {},
            },
        .RegisterModule =
            [](module::RegistrationContext& registration) noexcept
        {
            return app::DeclareHostAssetObserver(registration,
                                                 [](const app::HostAssetObservation& observation) noexcept
                                                 {
                                                     ++Observed().Opens;
                                                     EXPECT_NE(observation.Opened.InitialBatch, 0U);
                                                     Observed().ClosedHolders = observation.Closed.Holders.size();
                                                 });
        },
    };
    return &kDefinition;
}

struct EditorStage : testing::Test
{
    engine::EngineHost Host;
    project::EditorStage Stage{Host, kIdentity.Target};

protected:
    void SetUp() override
    {
        Observed() = {};
        const auto queries = project::StageQueries(std::array{
            ecs::QueryEcsModule,
            input::QueryInputModule,
            renderer::test::QueryTestRenderer,
            app::QueryApplicationModule,
            renderer::test::QueryTestBridge,
            QueryObserver,
        });
        ASSERT_TRUE(project::StartProjectHost(Host, {}, queries));
        Stage.SetCurrent([](const editor::PreviewResult&) { return true; });
    }
    void TearDown() override
    {
        ASSERT_TRUE(Stage.Close());
        EXPECT_TRUE(project::CloseProjectHost(Host));
    }
};

} // namespace pg::asset::test
