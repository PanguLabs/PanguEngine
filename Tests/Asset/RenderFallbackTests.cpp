#include "AssetFixture.h"
#include "FakeFrameBackend.h"
#include "RenderFixture.h"
#include "RenderSceneStore.h"
#include "RenderWorldFixture.h"
#include "StageStartup.h"
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetModule.h>
#include <AssetRef.h>
#include <AssetUpdate.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputModule.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <ScopeAccess.h>
#include <TaskModule.h>
#include <World.h>
#include <WorldRenderScene.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
namespace
{
using renderer::detail::RendererSessionTestAccess;
constexpr std::string_view kChecker = "07000000000000000000000000000000";
constexpr std::string_view kError = "08000000000000000000000000000000";
constexpr auto kOriginalPath = "CompiledAssets/Original.dds";
constexpr auto kErrorPath = "CompiledAssets/Error.recipe";
constexpr auto kRequiredPath = "CompiledAssets/Required.dds";

struct Options
{
    bool Installed{};
    bool BrokenError{};
    bool BrokenTexture{};
    bool Hard{};
    bool BindChecker{};
    bool RequiredPanel{};
    bool SecondMesh{};
    char RequiredPixel{'c'};
};

Bundle Stage(Options options = {})
{
    Bundle files;
    files.Entry.Catalogs.clear();
    files.Entry.Install = {};
    Json products = Json::array();
    Json members = Json::array();
    const auto add = [&](std::string_view id, std::string_view kind, std::string_view encoding,
                         const std::string& member, const std::string& bytes, Json dependencies = Json::array())
    {
        products.push_back({
            {"asset", id},
            {"subId", 0},
            {"kind", kind},
            {"encoding", encoding},
            {"encodingVersion", 1},
            {"member", member},
            {"dependencies", std::move(dependencies)},
        });
        members.push_back(Member(member, bytes));
        files.Pack->Files["CompiledAssets/" + member] = AsBytes(bytes);
    };
    add(kMesh, "Mesh", "geometry-tf", "Panel.bin", Triangle());
    const auto target = options.BindChecker ? kChecker : kTexture;
    const bool external = !options.Hard && !options.BindChecker;
    auto edge = Edge(target, "Texture", options.Hard);
    if (external)
    {
        edge.at("location") = "External";
        edge.emplace("provider", "Project");
    }
    add(kMaterial, "Material", "material-recipe", "Panel.recipe",
        Cbor({"PGMATERIAL", 1U, kMaterial, {target, 0U, 7U, options.Hard ? 0U : 1U, external ? 1U : 0U, 0U}}),
        Json::array({edge}));
    const deployment::ProductKey original{.Asset = std::string{kTexture}};
    if (!options.Hard)
    {
        files.Entry.Install.ExternalProducts.emplace(
            original, deployment::ExternalProduct{.Owner = "Project", .Provider = "Project", .Kind = "Texture"});
    }
    auto pixels = Dds();
    if (options.Installed)
    {
        pixels.at(148) = 'o';
        add(kTexture, "Texture", "dds", "Original.dds", options.BrokenTexture ? "bad" : pixels);
    }
    pixels.at(148) = 'c';
    add(kChecker, "Texture", "dds", "Checker.dds", pixels);
    add(kError, "Material", "material-recipe", "Error.recipe",
        options.BrokenError ? "bad" : Cbor({"PGMATERIAL", 1U, kError, {kChecker, 0U, 7U, 0U, 0U, 0U}}),
        Json::array({Edge(kChecker, "Texture", true)}));
    if (options.RequiredPanel)
    {
        constexpr std::string_view kRequiredMaterial = "09000000000000000000000000000000";
        constexpr std::string_view kRequired = "0a000000000000000000000000000000";
        add(kRequiredMaterial, "Material", "material-recipe", "Required.recipe",
            Cbor({"PGMATERIAL", 1U, kRequiredMaterial, {kRequired, 0U, 7U, 0U, 0U, 0U}}),
            Json::array({Edge(kRequired, "Texture", true)}));
        pixels.at(148) = options.RequiredPixel;
        add(kRequired, "Texture", "dds", "Required.dds", pixels);
    }
    if (options.SecondMesh)
    {
        add("0b000000000000000000000000000000", "Mesh", "geometry-tf", "Second.bin", Triangle());
    }
    std::ranges::sort(members.get_ref<Json::array_t&>(),
                      [](const auto& left, const auto& right) { return left.at("name") < right.at("name"); });
    files.AddCatalog("Project", "Catalog.json", products, members);
    auto& defaults = files.Entry.Startup.RenderDefaults.emplace();
    defaults.Roles.emplace("geometry", deployment::ProductKey{.Asset = std::string{kMesh}});
    defaults.Roles.emplace("baseColor", deployment::ProductKey{.Asset = std::string{kChecker}});
    defaults.Roles.emplace("errorMaterial", deployment::ProductKey{.Asset = std::string{kError}});
    defaults.OptionalTextures.insert(original);
    return files;
}

std::optional<app::HostAssetObservation>& Observation()
{
    static thread_local std::optional<app::HostAssetObservation> result;
    return result;
}

const module::ModuleDefinition* QueryObserver() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xa2}}},
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "Fallback",
                .BuildIdentity = {},
            },
        .RegisterModule =
            [](module::RegistrationContext& registration) noexcept
        {
            return app::DeclareHostAssetObserver(registration, [](const app::HostAssetObservation& stats) noexcept
                                                 { Observation() = stats; });
        },
    };
    return &kDefinition;
}

struct RenderFallback : testing::Test
{
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    std::unique_ptr<project::StageSession> Current;
    module::ScopeBorrow<renderer::RendererSession> Session;
    renderer::test::View View;
    renderer::test::View Other;
    std::optional<app::SceneResourceFailure> Failure;

protected:
    void SetUp() override
    {
        Observation().reset();
        const std::array queries{
            task::QueryTaskModule,
            QueryAssetModule,
            ecs::QueryEcsModule,
            input::QueryInputModule,
            renderer::test::QueryTestRenderer,
            app::QueryApplicationModule,
            renderer::test::QueryTestBridge,
            QueryObserver,
        };
        engine::HostStartupConfig config;
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = log::OutputMask::kNone;
        ASSERT_TRUE(Host.Start(config, Report));
    }

    void Start(const Bundle& files)
    {
        auto view = files.Open();
        ASSERT_TRUE(view) << view.error().Field << view.error().Member;
        std::string diagnostic;
        auto stage = project::StartStageSession(Host, std::move(*view), "", {}, diagnostic);
        ASSERT_TRUE(stage) << diagnostic;
        Current = std::make_unique<project::StageSession>(std::move(*stage));
        auto access = renderer::AcquireRenderer(Host);
        ASSERT_TRUE(access);
        auto session = access->TryBorrow();
        ASSERT_TRUE(session);
        Session = std::move(*session);
        ASSERT_TRUE(Session->Open({}));
        ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, Report, *Session, View));
        AddPanel(View);
    }

    static void AddPanel(const renderer::test::View& view, unsigned material = 5)
    {
        view.World->Native().entity().set(scene::SceneRenderable{
            .Mesh = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"}},
            .Material =
                {
                    .Value = {},
                    .Product = scene::ResourceProduct{.Asset = Id(material).Asset.Bytes, .Kind = "Material"},
                },
        });
    }

    void Close()
    {
        for (auto* view : {&Other, &View})
        {
            if (!view->Scope.IsValid())
            {
                continue;
            }
            view->World.Release();
            view->Bridge.Release();
            EXPECT_TRUE(Host.BeginCloseScope(view->Scope, Report));
            EXPECT_TRUE(Host.TryFinishCloseScope(view->Scope, Report));
            view->Scope = {};
        }
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
            Session.Release();
        }
        Current.reset();
    }

    void TearDown() override
    {
        Close();
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }

    [[nodiscard]] auto& Manager() const { return Current->Assets->Manager(); }
    [[nodiscard]] auto& Backend() const { return RendererSessionTestAccess::FakeBackend(*Session); }
    [[nodiscard]] const LoadReport* FailureReport() const
    {
        return Failure && Failure->Report ? &*Failure->Report : nullptr;
    }
    [[nodiscard]] Status Sync() { return Sync(View); }
    [[nodiscard]] Status Sync(renderer::test::View& view, bool preview = false)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        for (;;)
        {
            auto result = view.Bridge->SyncWithDiagnostics(*view.World, *Session, Failure, preview);
            if (result || result.error() != renderer::MakeRendererError(renderer::RendererStage::kScene,
                                                                        renderer::RendererError::kBusy))
            {
                return result;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                ADD_FAILURE() << "场景同步超时";
                return result;
            }
            std::this_thread::yield();
        }
    }

    void Refresh(const Bundle& files) const
    {
        auto view = files.Open();
        ASSERT_TRUE(view) << view.error().Field;
        ASSERT_TRUE(Current->Refresh(std::move(*view), UpdateReason::kRefresh));
    }

    void CheckDisplay(char pixel, unsigned count = 1) const { CheckDisplay(View, pixel, count); }
    void CheckRecovery(bool meshFirst)
    {
        ASSERT_NO_FATAL_FAILURE(Start(Stage()));
        View.World->Native().each<scene::SceneRenderable>(
            [](scene::SceneRenderable& panel)
            {
                if (panel.Mesh.Product && panel.Material.Product)
                {
                    panel.Mesh.Product->Asset = Id(11).Asset.Bytes;
                    panel.Material.Product->Asset = Id(9).Asset.Bytes;
                }
            });
        const auto check = [&](bool mesh, bool material)
        {
            ASSERT_TRUE(Sync(View, true));
            if (!mesh || !material)
            {
                ASSERT_NE(FailureReport(), nullptr);
                EXPECT_EQ(FailureReport()->Id, Id(mesh ? 9 : 11));
            }
            else
            {
                EXPECT_FALSE(Failure);
            }
            const auto stats = Manager().Inspect();
            const auto external = [&](unsigned id)
            {
                const auto found = std::ranges::find(stats.Holders, Id(id), &AssetHolders::Id);
                return found == stats.Holders.end() ? 0U : found->External;
            };
            EXPECT_EQ(external(11), mesh ? 1U : 0U);
            EXPECT_EQ(external(9), material ? 1U : 0U);
            EXPECT_EQ(external(4), mesh ? 1U : 2U);
            EXPECT_EQ(external(8), material ? 1U : 2U);
            CheckDisplay(material ? 'r' : 'c');
            ASSERT_TRUE(Sync(View, true));
            EXPECT_EQ(Manager().Inspect().PhysicalReads, stats.PhysicalReads);
            EXPECT_EQ(Manager().Inspect().AdmissionAttempts, stats.AdmissionAttempts);
        };
        ASSERT_NO_FATAL_FAILURE(check(false, false));
        ASSERT_NO_FATAL_FAILURE(
            Refresh(Stage({.RequiredPanel = !meshFirst, .SecondMesh = meshFirst, .RequiredPixel = 'r'})));
        ASSERT_NO_FATAL_FAILURE(check(meshFirst, !meshFirst));
        ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.RequiredPanel = true, .SecondMesh = true, .RequiredPixel = 'r'})));
        ASSERT_NO_FATAL_FAILURE(check(true, true));
    }
    void CheckDisplay(const renderer::test::View& view, char pixel, unsigned count = 1) const
    {
        const auto& records = *RendererSessionTestAccess::Scenes(*Session).Find(view.Scene);
        unsigned visible{};
        records.Instances.Visit(
            [&](auto, const auto& instance)
            {
                const auto texture = records.Materials.Find(instance.Material.Key)->Texture;
                EXPECT_EQ(Backend().TextureContent(texture).front(), pixel);
                ++visible;
            });
        EXPECT_EQ(visible, count);
    }
};

using AuthorScene = RenderFallback;
TEST_F(AuthorScene, MissingAndRestored)
{
    const auto files = Stage({.BrokenError = true});
    auto view = files.Open();
    ASSERT_TRUE(view);
    std::string diagnostic;
    ASSERT_FALSE(project::StartStageSession(Host, std::move(*view), "", {}, diagnostic));
    const auto defaultFailureCount = files.Pack->Reads.at(kErrorPath);
    EXPECT_EQ(defaultFailureCount, 1U);
    EXPECT_NE(diagnostic.find("errorMaterial"), std::string::npos);
    ASSERT_NO_FATAL_FAILURE(Start(Stage({.BindChecker = true})));
    AddPanel(View, 9);
    ASSERT_TRUE(Sync(View, true));
    ASSERT_NE(FailureReport(), nullptr);
    const auto originalProduct = Id(9);
    EXPECT_EQ(FailureReport()->Id, originalProduct);
    const auto missing = AssetRef<app::MaterialAsset>(originalProduct).Get(Manager());
    const bool markedReady = missing && *missing;
    EXPECT_FALSE(markedReady);
    CheckDisplay('c', 2);
    const auto attempt = FailureReport()->Attempt;
    ASSERT_TRUE(Sync(View, true));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Attempt, attempt);
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.BindChecker = true, .RequiredPanel = true})));
    ASSERT_TRUE(Sync(View, true));
    EXPECT_FALSE(Failure);
    const auto stats = Manager().Inspect();
    const auto holder = std::ranges::find(stats.Holders, originalProduct, &AssetHolders::Id);
    ASSERT_NE(holder, stats.Holders.end());
    EXPECT_EQ(holder->External, 1U);
    const auto restoredProduct = holder->Id;
    EXPECT_EQ(restoredProduct, originalProduct);
    const auto restored = AssetRef<app::MaterialAsset>(originalProduct).Get(Manager());
    ASSERT_TRUE(restored && *restored);
    const auto material = restored->Borrow();
    ASSERT_TRUE(material);
    EXPECT_EQ((*material)->BaseColor.GetProductId(), Id(10));
}

TEST_F(AuthorScene, KeepLastBinding)
{
    ASSERT_NO_FATAL_FAILURE(Start(Stage({.Installed = true})));
    ASSERT_TRUE(Sync(View, true));
    CheckDisplay('o');
    View.World->Native().each<scene::SceneRenderable>([](scene::SceneRenderable& panel)
                                                      { panel.Material.Product->Asset = Id(9).Asset.Bytes; });
    ASSERT_TRUE(Sync(View, true));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(9));
    CheckDisplay('o');
    ASSERT_TRUE(Session->Reopen({}));
    CheckDisplay('o');
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.Installed = true, .RequiredPanel = true})));
    ASSERT_TRUE(Sync(View, true));
    EXPECT_FALSE(Failure);
    CheckDisplay('c');
}

TEST_F(AuthorScene, MissingGeometry)
{
    ASSERT_NO_FATAL_FAILURE(Start(Stage({.BindChecker = true, .RequiredPanel = true})));
    View.World->Native().each<scene::SceneRenderable>(
        [](scene::SceneRenderable& panel)
        {
            if (panel.Mesh.Product && panel.Material.Product)
            {
                panel.Mesh.Product->Asset = Id(11).Asset.Bytes;
                panel.Material.Product->Asset = Id(9).Asset.Bytes;
            }
        });
    ASSERT_TRUE(Sync(View, true));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(11));
    CheckDisplay('c');
    const auto stats = Manager().Inspect();
    const auto material = std::ranges::find(stats.Holders, Id(9), &AssetHolders::Id);
    ASSERT_NE(material, stats.Holders.end());
    EXPECT_EQ(material->External, 1U);
}

TEST_F(AuthorScene, RestoreMeshFirst) { CheckRecovery(true); }
TEST_F(AuthorScene, RestoreMaterialFirst) { CheckRecovery(false); }

TEST_F(AuthorScene, MissingMeshColdTexture)
{
    const auto files = Stage({.Installed = true});
    ASSERT_NO_FATAL_FAILURE(Start(files));
    View.World->Native().each<scene::SceneRenderable>(
        [](scene::SceneRenderable& panel)
        {
            if (panel.Mesh.Product)
            {
                panel.Mesh.Product->Asset = Id(11).Asset.Bytes;
            }
        });
    ASSERT_FALSE(files.Pack->Reads.contains(kOriginalPath));
    ASSERT_TRUE(Sync(View, true));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(11));
    CheckDisplay('o');
    ASSERT_TRUE(Sync(View, true));
    ASSERT_TRUE(files.Pack->Reads.contains(kOriginalPath));
    EXPECT_EQ(files.Pack->Reads.at(kOriginalPath), 1U);
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.Installed = true, .SecondMesh = true})));
    ASSERT_TRUE(Sync(View, true));
    EXPECT_FALSE(Failure);
    CheckDisplay('o');
}

TEST_F(AuthorScene, SoftDecodeFailure)
{
    const auto files = Stage({.Installed = true, .BrokenTexture = true});
    ASSERT_NO_FATAL_FAILURE(Start(files));
    ASSERT_TRUE(Sync(View, true));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(6));
    EXPECT_EQ(FailureReport()->Stage, LoadStage::kDecode);
    CheckDisplay('c');
    ASSERT_TRUE(Sync(View, true));
    EXPECT_EQ(files.Pack->Reads.at(kOriginalPath), 1U);
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.Installed = true})));
    ASSERT_TRUE(Sync(View, true));
    EXPECT_FALSE(Failure);
    CheckDisplay('o');
}

TEST_F(RenderFallback, BrokenErrorMaterial)
{
    const auto files = Stage({.BrokenError = true});
    auto view = files.Open();
    ASSERT_TRUE(view) << view.error().Field;
    std::string diagnostic;
    auto stage = project::StartStageSession(Host, std::move(*view), "", {}, diagnostic);
    ASSERT_FALSE(stage);
    EXPECT_EQ(stage.error(), MakeAssetError(AssetError::kUndeclaredDependency));
    EXPECT_NE(diagnostic.find("errorMaterial"), std::string::npos);
    EXPECT_EQ(diagnostic.find("code="), diagnostic.rfind("code="));
    EXPECT_NE(diagnostic.find("code="), std::string::npos);
    EXPECT_EQ(files.Pack->Reads.at(kErrorPath), 1U);
    EXPECT_EQ(files.Pack->Reads.at("CompiledAssets/Checker.dds"), 1U);
    const auto& observed = Observation();
    if (!observed)
    {
        FAIL() << "没有收到宿主关闭快照";
    }
    EXPECT_EQ(observed->Draining.External, 0U);
    EXPECT_TRUE(observed->Closed.Holders.empty());
    ASSERT_NO_FATAL_FAILURE(Start(Stage()));
}

TEST_F(RenderFallback, OptionalRecovers)
{
    const auto files = Stage();
    ASSERT_NO_FATAL_FAILURE(Start(files));
    EXPECT_EQ(Manager().Inspect().External, 3U);
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Failure, MakeAssetError(AssetError::kNotInstalled));
    EXPECT_EQ(FailureReport()->Id, Id(6));
    EXPECT_FALSE(files.Pack->Reads.contains(kOriginalPath));
    {
        const auto parent = AssetRef<app::MaterialAsset>(Id(5)).Get(Manager());
        ASSERT_TRUE(parent && *parent);
        const auto value = parent->Borrow();
        ASSERT_TRUE(value);
        EXPECT_EQ((*value)->BaseColor.GetProductId(), Id(6));
        const auto original = (*value)->BaseColor.Get(Manager());
        EXPECT_TRUE(original && !*original);
    }
    CheckDisplay('c');
    AddPanel(View);
    ASSERT_TRUE(Sync());
    CheckDisplay('c', 2);
    const auto installed = Stage({.Installed = true});
    ASSERT_NO_FATAL_FAILURE(Refresh(installed));
    ASSERT_TRUE(Sync());
    EXPECT_FALSE(Failure);
    CheckDisplay('o', 2);
    EXPECT_EQ(installed.Pack->Reads.at(kOriginalPath), 1U);
    Close();
    const auto& observed = Observation();
    if (!observed)
    {
        FAIL() << "没有收到宿主关闭快照";
    }
    EXPECT_EQ(observed->Loaded.External, 3U);
    EXPECT_EQ(observed->Draining.External, 0U);
    EXPECT_TRUE(observed->Closed.Holders.empty());
}

TEST_F(RenderFallback, RetryWaitsForGpu)
{
    const auto files = Stage({.Installed = true});
    auto original = files.Pack->Files.extract(kOriginalPath);
    ASSERT_NO_FATAL_FAILURE(Start(files));
    ASSERT_TRUE(Sync());
    if (!Failure)
    {
        FAIL() << "冷读时未报告替代项";
    }
    EXPECT_EQ(Failure->Substitutions, (std::vector{Id(6)}));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Failure, MakeAssetError(AssetError::kReadFailed));
    CheckDisplay('c');
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(files.Pack->Reads.at(kOriginalPath), 1U);
    ASSERT_TRUE(Current->Assets->RetryVisibleAsset(*FailureReport()));
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(files.Pack->Reads.at(kOriginalPath), 2U);
    CheckDisplay('c');
    files.Pack->Files.insert(std::move(original));
    ASSERT_TRUE(View.Bridge->RetryAsset(*FailureReport()));
    Backend().FailNext(renderer::RendererStage::kScene, renderer::RendererError::kAssetUploadFailed,
                       {.Source = NativeErrorSourceId{81}, .Value = -1});
    const auto failed = Sync();
    ASSERT_FALSE(failed);
    EXPECT_EQ(renderer::GetRendererCause(failed.error()), renderer::RendererError::kAssetUploadFailed);
    CheckDisplay('c');
    ASSERT_TRUE(Sync());
    EXPECT_FALSE(Failure);
    CheckDisplay('o');
    EXPECT_EQ(files.Pack->Reads.at(kOriginalPath), 3U);
    View.World->Native().remove_all<scene::SceneRenderable>();
    ASSERT_TRUE(Sync());
    ASSERT_TRUE(Manager().TryUnload(Id(6)));
    files.Pack->Files.erase(kOriginalPath);
    AddPanel(View);
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Failure, MakeAssetError(AssetError::kReadFailed));
    CheckDisplay('c');
}

TEST_F(RenderFallback, SharedRetryAbortsTogether)
{
    const auto files = Stage({.Installed = true});
    auto original = files.Pack->Files.extract(kOriginalPath);
    ASSERT_NO_FATAL_FAILURE(Start(files));
    AddPanel(View);
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    CheckDisplay('c', 2);
    files.Pack->Files.insert(std::move(original));
    ASSERT_TRUE(View.Bridge->RetryAsset(*FailureReport()));
    Backend().FailNext(renderer::RendererStage::kScene, renderer::RendererError::kAssetUploadFailed,
                       {.Source = NativeErrorSourceId{81}, .Value = -1});
    ASSERT_FALSE(Sync());
    CheckDisplay('c', 2);
    ASSERT_TRUE(Sync());
    CheckDisplay('o', 2);
}

TEST_F(RenderFallback, ReplaceLastInstanceDuringRecovery)
{
    ASSERT_NO_FATAL_FAILURE(Start(Stage()));
    ASSERT_TRUE(Sync());
    CheckDisplay('c');
    const auto installed = Stage({.Installed = true});
    ASSERT_NO_FATAL_FAILURE(Refresh(installed));
    Backend().FailNext(renderer::RendererStage::kScene, renderer::RendererError::kAssetUploadFailed,
                       {.Source = NativeErrorSourceId{81}, .Value = -1});
    const auto failed = Sync();
    ASSERT_FALSE(failed);
    EXPECT_EQ(renderer::GetRendererCause(failed.error()), renderer::RendererError::kAssetUploadFailed);
    CheckDisplay('c');
    View.World->Native().remove_all<scene::SceneRenderable>();
    AddPanel(View);
    ASSERT_TRUE(Sync());
    EXPECT_FALSE(Failure);
    CheckDisplay('o');
    EXPECT_EQ(installed.Pack->Reads.at(kOriginalPath), 1U);
}

TEST_F(RenderFallback, RequiredFailureTakesPriority)
{
    const auto files = Stage({.RequiredPanel = true});
    auto required = files.Pack->Files.extract(kRequiredPath);
    ASSERT_NO_FATAL_FAILURE(Start(files));
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(6));
    AddPanel(View, 9);
    const auto blocked = Sync();
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error(), MakeAssetError(AssetError::kReadFailed));
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(10));
    EXPECT_EQ(FailureReport()->Requested.Id, Id(9));
    EXPECT_EQ(FailureReport()->Failure, blocked.error());
    files.Pack->Files.insert(std::move(required));
    ASSERT_TRUE(Current->Assets->RetryVisibleAsset(*FailureReport()));
    ASSERT_TRUE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Id, Id(6));
    EXPECT_EQ(files.Pack->Reads.at(kRequiredPath), 2U);
    CheckDisplay('c', 2);
}

TEST_F(RenderFallback, RebindToMissing)
{
    ASSERT_NO_FATAL_FAILURE(Start(Stage({.BindChecker = true})));
    ASSERT_TRUE(Sync());
    CheckDisplay('c');
    EXPECT_FALSE(Failure);
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage()));
    ASSERT_TRUE(Sync());
    CheckDisplay('c');
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Failure, MakeAssetError(AssetError::kNotInstalled));
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.BindChecker = true})));
    ASSERT_TRUE(Sync());
    EXPECT_FALSE(Failure);
    CheckDisplay('c');
}

TEST_F(RenderFallback, SecondSceneRejectsRecovery)
{
    ASSERT_NO_FATAL_FAILURE(Start(Stage()));
    ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, Report, *Session, Other));
    AddPanel(Other);
    ASSERT_TRUE(Sync());
    ASSERT_TRUE(Sync(Other));
    CheckDisplay('c');
    CheckDisplay(Other, 'c');
    ASSERT_NO_FATAL_FAILURE(Refresh(Stage({.Installed = true})));
    const auto* second = RendererSessionTestAccess::Scenes(*Session).Find(Other.Scene);
    ASSERT_NE(second, nullptr);
    Backend().Controls().FailReplacement = renderer::TextureId{.Scene = Other.Scene, .Key = second->Textures.Next()};
    const auto result = Sync();
    ASSERT_FALSE(result);
    EXPECT_EQ(renderer::GetRendererCause(result.error()), renderer::RendererError::kAssetUploadFailed);
    CheckDisplay('c');
    CheckDisplay(Other, 'c');
    Backend().Controls().FailReplacement.reset();
    ASSERT_TRUE(Sync());
    CheckDisplay('o');
    CheckDisplay(Other, 'o');
    ASSERT_TRUE(Sync(Other));
    EXPECT_FALSE(Failure);
}

TEST_F(RenderFallback, StrictRequired)
{
    auto files = Stage({.Installed = true, .Hard = true});
    EXPECT_FALSE(files.Open());
    if (!files.Entry.Startup.RenderDefaults)
    {
        FAIL() << "缺少默认集";
    }
    files.Entry.Startup.RenderDefaults->OptionalTextures.clear();
    files.Pack->Files.erase(kOriginalPath);
    ASSERT_NO_FATAL_FAILURE(Start(files));
    EXPECT_FALSE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Requested.Id, Id(5));
    EXPECT_EQ(FailureReport()->Id, Id(6));
    CheckDisplay('c', 0);
}

TEST_F(RenderFallback, UndeclaredAndRecursive)
{
    auto files = Stage();
    if (!files.Entry.Startup.RenderDefaults)
    {
        FAIL() << "缺少默认集";
    }
    auto& defaults = *files.Entry.Startup.RenderDefaults;
    defaults.OptionalTextures.insert(defaults.Roles.at("baseColor"));
    EXPECT_FALSE(files.Open());
    defaults.OptionalTextures.clear();
    ASSERT_NO_FATAL_FAILURE(Start(files));
    EXPECT_FALSE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Failure, MakeAssetError(AssetError::kNotInstalled));
    CheckDisplay('c', 0);
}

TEST_F(RenderFallback, DecodeRemainsStrict)
{
    ASSERT_NO_FATAL_FAILURE(Start(Stage({.Installed = true, .BrokenTexture = true})));
    EXPECT_FALSE(Sync());
    ASSERT_NE(FailureReport(), nullptr);
    EXPECT_EQ(FailureReport()->Stage, LoadStage::kDecode);
    CheckDisplay('c', 0);
}
} // namespace
} // namespace pg::asset::test
