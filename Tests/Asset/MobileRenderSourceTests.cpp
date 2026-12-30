#include "AssetFixture.h"
#include "AssetSourceAccess.h"
#include "FakeFrameBackend.h"
#include "RenderFixture.h"
#include "RenderWorldFixture.h"
#include "SceneTransfers.h"
#include "StageStartup.h"
#include <ApplicationModule.h>
#include <AssetManager.h>
#include <AssetModule.h>
#include <AssetUpdate.h>
#include <Deployment/AssetSourceAdapter.h>
#include <Deployment/Catalog.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputModule.h>
#include <LogTypes.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <ScopeAccess.h>
#include <TaskModule.h>
#include <World.h>
#include <WorldRenderScene.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <memory>
#include <semaphore>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace pg::asset::test
{
namespace
{
using detail::AssetSourceAccess;
using renderer::detail::RendererSessionTestAccess;

Bundle MobileBundle(char pixel)
{
    Bundle files;
    files.Entry.Catalogs.clear();
    files.Entry.Install = {};
    files.Pack->Files.clear();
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
    auto texture = Dds();
    texture.at(148) = pixel;
    add(kMesh, "Mesh", "geometry-tf", "Panel.bin", Triangle());
    add(kMaterial, "Material", "material-recipe", "Wall.recipe",
        Cbor({"PGMATERIAL", 1U, kMaterial, {kTexture, 0U, 7U, 0U, 0U, 0U}}),
        Json::array({Edge(kTexture, "Texture", true)}));
    add(kTexture, "Texture", "dds", "Wall.tex", texture);
    files.AddCatalog("Project", "catalog.json", products, members);
    return files;
}

struct MobileRenderSource : testing::Test
{
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    std::unique_ptr<project::StageSession> Stage;
    module::ScopeBorrow<renderer::RendererSession> Session;
    renderer::test::View View;

    void Start(deployment::DeploymentView view, const std::filesystem::path& root = {})
    {
        const std::array queries{
            task::QueryTaskModule,
            QueryAssetModule,
            ecs::QueryEcsModule,
            input::QueryInputModule,
            renderer::test::QueryTestRenderer,
            app::QueryApplicationModule,
            renderer::test::QueryTestBridge,
        };
        engine::HostStartupConfig config;
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = log::OutputMask::kNone;
        ASSERT_TRUE(Host.Start(config, Report));
        std::string diagnostic;
        auto session = project::StartStageSession(Host, std::move(view), "", root, diagnostic);
        ASSERT_TRUE(session) << diagnostic;
        Stage = std::make_unique<project::StageSession>(std::move(*session));
        auto access = renderer::AcquireRenderer(Host);
        ASSERT_TRUE(access);
        auto borrowed = access->TryBorrow();
        ASSERT_TRUE(borrowed);
        Session = std::move(*borrowed);
        ASSERT_TRUE(Session->Open({}));
    }

    void Stop()
    {
        if (View.Scope.IsValid())
        {
            View.World.Release();
            View.Bridge.Release();
            EXPECT_TRUE(Host.BeginCloseScope(View.Scope, Report));
            EXPECT_TRUE(Host.TryFinishCloseScope(View.Scope, Report));
            View.Scope = {};
        }
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
            Session.Release();
        }
        Stage.reset();
    }

protected:
    void TearDown() override
    {
        Stop();
        if (Host.GetState() == engine::HostState::kReady)
        {
            EXPECT_TRUE(Host.BeginShutdown(Report));
            EXPECT_TRUE(Host.TryFinishShutdown(Report));
        }
    }
};

struct ActivityEvents
{
    std::binary_semaphore Reading{0};
    std::binary_semaphore Resume{0};
    std::array<std::atomic<unsigned>, 2> Releases{};
    std::atomic<bool> Shutdown;
    std::atomic<unsigned> CallbacksAfterShutdown;
};

struct ActivityProvider
{
    ActivityProvider(std::shared_ptr<ActivityEvents> events, unsigned generation)
        : Events(std::move(events))
        , Generation(generation)
    {
    }
    ActivityProvider(const ActivityProvider&) = delete;
    ActivityProvider(ActivityProvider&&) = delete;
    ActivityProvider& operator=(const ActivityProvider&) = delete;
    ActivityProvider& operator=(ActivityProvider&&) = delete;
    std::shared_ptr<ActivityEvents> Events;
    unsigned Generation{};
    ~ActivityProvider() { ++Events->Releases.at(Generation); }
};

TEST_F(MobileRenderSource, ActivityRetiresDuringRead)
{
    const auto files = MobileBundle('a');
    ASSERT_TRUE(files.Open());
    const auto events = std::make_shared<ActivityEvents>();
    auto activity = std::make_shared<ActivityProvider>(events, 1U);
    const deployment::Source package{
        [activity, pack = files.Pack](std::string_view path, std::uint64_t) -> deployment::Checked<deployment::Bytes>
        {
            auto& state = *activity->Events;
            if (state.Shutdown)
            {
                ++state.CallbacksAfterShutdown;
            }
            else if (path.ends_with("Panel.bin"))
            {
                state.Reading.release();
                state.Resume.acquire();
            }
            return pack->Files.at(std::string{path});
        }};
    auto view = deployment::OpenDeployment(package, kIdentity, deployment::Layout::kBundle);
    ASSERT_TRUE(view);
    ASSERT_NO_FATAL_FAILURE(Start(std::move(*view)));
    const auto stale = Stage->Assets->Source();
    auto& work = RendererSessionTestAccess::FakeBackend(*Session).Work();
    const auto upload = work.Begin(std::make_shared<ActivityProvider>(events, 0U));
    ASSERT_TRUE(upload);
    const auto inbox = work.Notifications();
    const auto read = [&] { return AssetSourceAccess::ReadStored(stale, {.Owner = Id(4)}, 1024); };
    std::jthread worker(
        [&]
        {
            EXPECT_TRUE(read());
            inbox->ReadEnded(*upload);
        });
    const bool reading = events->Reading.try_acquire_for(std::chrono::seconds{5});
    activity.reset();
    package.RetirePackage();
    EXPECT_FALSE(deployment::MakeAssetSource(Stage->View));
    EXPECT_EQ(events->Releases.at(1).load(), 0U);
    events->Resume.release();
    worker.join();
    ASSERT_TRUE(reading);
    EXPECT_EQ(events->Releases.at(0).load(), 0U);
    ASSERT_TRUE(work.Drain());
    EXPECT_EQ(events->Releases.at(0).load(), 1U);
    Stop();
    EXPECT_EQ(events->Releases.at(1).load(), 1U);
    events->Shutdown = true;
    EXPECT_FALSE(read());
    EXPECT_EQ(events->CallbacksAfterShutdown.load(), 0U);
    EXPECT_EQ(Host.GetState(), engine::HostState::kReady);
}

TEST_F(MobileRenderSource, BundleReopenBeforeHostExit)
{
    const auto files = MobileBundle('a');
    ASSERT_TRUE(files.Open());
    const std::filesystem::path root{"App"};
    for (const auto& [name, bytes] : files.Pack->Files)
    {
        std::error_code error;
        std::filesystem::create_directories((root / name).parent_path(), error);
        ASSERT_FALSE(error);
        std::ofstream output{root / name, std::ios::binary};
        for (const auto byte : bytes)
        {
            output.put(static_cast<char>(byte));
        }
        output.close();
        ASSERT_TRUE(output);
    }
    auto directory = deployment::OpenFiles(root);
    ASSERT_TRUE(directory);
    auto view = deployment::OpenDeployment(std::move(*directory), kIdentity, deployment::Layout::kBundle);
    ASSERT_TRUE(view);
    ASSERT_NO_FATAL_FAILURE(Start(std::move(*view), root));
    ASSERT_TRUE(deployment::BorrowFileDirectory(Stage->View->Source));
    const std::weak_ptr<const deployment::DeploymentView> lifetime = Stage->View;
    ASSERT_NO_FATAL_FAILURE(renderer::test::CreateView(Host, Report, *Session, View));
    const scene::SceneRenderable panel{
        .Mesh = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(4).Asset.Bytes, .Kind = "Mesh"}},
        .Material = {.Value = {}, .Product = scene::ResourceProduct{.Asset = Id(5).Asset.Bytes, .Kind = "Material"}},
    };
    View.World->Native().entity().set(panel);
    View.World->Native().entity().set(panel);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (true)
    {
        const auto ready = View.Bridge->Sync(*View.World, *Session);
        if (ready)
        {
            break;
        }
        ASSERT_EQ(renderer::GetRendererCause(ready.error()), renderer::RendererError::kBusy);
        ASSERT_LT(std::chrono::steady_clock::now(), deadline);
        std::this_thread::yield();
    }
    auto& manager = Stage->Assets->Manager();
    const auto next = MobileBundle('b');
    auto candidate = next.Open();
    ASSERT_TRUE(candidate);
    auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*candidate)));
    ASSERT_TRUE(source);
    auto ticket = manager.PrepareUpdate(std::move(*source), UpdateReason::kRefresh);
    ASSERT_TRUE(ticket);
    const auto before = manager.Inspect().PhysicalReads;
    const auto generation = Session->OverlayDeviceGeneration();
    ASSERT_TRUE(Session->Reopen({}));
    EXPECT_GT(Session->OverlayDeviceGeneration(), generation);
    constexpr unsigned kExpectedUniqueProducts = 2; // 两个实例共用一个网格和一张纹理。
    EXPECT_EQ(manager.Inspect().PhysicalReads - before, kExpectedUniqueProducts);
    const auto& uploads = RendererSessionTestAccess::FakeBackend(*Session).Observations().MemoryTextureUploads;
    const auto published = uploads.size();
    EXPECT_FALSE(manager.CommitUpdate(*ticket));
    EXPECT_EQ(uploads.size() - published, 0U);
    Stop();
    EXPECT_TRUE(lifetime.expired());
    EXPECT_EQ(Host.GetState(), engine::HostState::kReady);
}
} // namespace
} // namespace pg::asset::test
