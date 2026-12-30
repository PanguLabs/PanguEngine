#include "../ECS/EcsHostFixture.h"
#include "FakeFrameBackend.h"
#include "FixtureGraphics.h"
#include "GraphicsApplication.h"
#include "NativeSurface.h"
#include "RenderSceneStore.h"
#include "RenderWorldFixture.h"

#include <EcsModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <GameEntry.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <LogTypes.h>
#include <PanguApplication.h>
#include <RendererAccess.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneTransform.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <flecs.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace pg::app
{
namespace
{
// OnFrame 的公开签名没有测试上下文参数，仅在本用例的同步调用中借用。
const renderer::detail::FakeFrameBackend*
    gTriangleBackend{}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
constexpr LinearColor kBackground{};
bool gDrawIndexed{}; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
constexpr auto kVertices = std::to_array<TriangleVertex>({
    {.X = -0.75F, .Y = -0.25F, .Color = {.R = 1.0F}},
    {.X = 0.25F, .Y = -0.25F, .Color = {.G = 1.0F}},
    {.X = -0.25F, .Y = 0.75F, .Color = {.B = 1.0F}},
});
} // namespace

Result<LoopControl> OnFrame(GraphicsContext& graphics) noexcept
{
    if (gDrawIndexed)
    {
        const auto reopened = graphics.ReopenGraphics();
        if (!reopened)
        {
            return std::unexpected(reopened.error());
        }
        const renderer::MeshTransform transform{.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5F, 0, 0, 1}};
        const auto frame = graphics.PresentIndexedMesh(kBackground, transform);
        return frame ? Result<LoopControl>{LoopControl::kStop} : std::unexpected(frame.error());
    }
    if (gTriangleBackend != nullptr)
    {
        auto invalidPosition = kVertices;
        invalidPosition.front().X = std::numeric_limits<float>::quiet_NaN();
        auto invalidColor = kVertices;
        invalidColor.back().Color.G = std::numeric_limits<float>::infinity();

        for (const auto& invalid : {invalidPosition, invalidColor})
        {
            const auto result = graphics.PresentTriangle(kBackground, invalid);
            EXPECT_FALSE(result);
            if (!result)
            {
                EXPECT_EQ(result.error().Domain(), renderer::kRendererErrorDomain);
                EXPECT_EQ(renderer::GetRendererStage(result.error()), renderer::RendererStage::kSubmit);
                EXPECT_EQ(renderer::GetRendererCause(result.error()), renderer::RendererError::kInvalidVertex);
            }
            const auto& events = gTriangleBackend->Observations().Events;
            using renderer::detail::BackendCall;
            for (const auto call :
                 {BackendCall::kPrepareTriangle, BackendCall::kAcquire, BackendCall::kSubmit, BackendCall::kPresent})
            {
                EXPECT_EQ(std::ranges::count(events, call, &renderer::detail::BackendEvent::Call), 0);
            }
        }

        const auto frame = graphics.PresentTriangle(kBackground, kVertices);
        EXPECT_EQ(frame, FrameResult::kPresentRequested);
        return frame ? Result<LoopControl>{LoopControl::kStop} : std::unexpected(frame.error());
    }
    const auto frame = graphics.Present({});
    return frame ? Result<LoopControl>{LoopControl::kStop} : std::unexpected(frame.error());
}
} // namespace pg::app

namespace pg::renderer::detail
{
namespace
{
class TestWindow final : public app::detail::DesktopWindow
{
public:
    [[nodiscard]] Result<std::optional<app::detail::Drawable>> Poll() noexcept override
    {
        return app::detail::Drawable{
            .Surface = NativeSurface{WaylandSurface{}},
            .Size = {.Width = 800, .Height = 600},
        };
    }
    [[nodiscard]] Status WaitForEvent() noexcept override { return {}; }
};

class RestoredWindow final : public app::detail::DesktopWindow
{
public:
    [[nodiscard]] Result<std::optional<app::detail::Drawable>> Poll() noexcept override
    {
        if (++Polls == 2)
        {
            return app::detail::Drawable{.Surface = NativeSurface{WaylandSurface{}}, .Size = {}};
        }
        return app::detail::Drawable{.Surface = NativeSurface{WaylandSurface{}}, .Size = {.Width = 800, .Height = 600}};
    }

    [[nodiscard]] Status WaitForEvent() noexcept override
    {
        ++Waits;
        return {};
    }

    unsigned Polls{};
    unsigned Waits{};
};

class RestoredGame final
{
public:
    explicit RestoredGame(unsigned& starts) noexcept
        : Starts(&starts)
    {
    }

    [[nodiscard]] Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept
    {
        ++*Starts;
        return {};
    }

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (const auto presented = graphics.Present({}); !presented)
        {
            return std::unexpected(presented.error());
        }
        return ++Frames == 2 ? app::LoopControl::kStop : app::LoopControl::kContinue;
    }

    static void Stop() noexcept {}

private:
    unsigned* Starts;
    unsigned Frames{};
};

class RecoveryGame final
{
public:
    explicit RecoveryGame(FakeFrameBackend& backend)
        : Backend(&backend)
    {
    }

    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (++Frames == 1)
        {
            return FailReopen(graphics);
        }

        const RenderView view{.WorldToClip = kIdentity};
        for (const auto& candidate : {view, RenderView{}})
        {
            const auto draw = graphics.PresentScene(Scene, candidate, {});
            EXPECT_FALSE(draw);
            if (!draw)
            {
                EXPECT_EQ(draw.error(), RecoveryFailure);
            }
            EXPECT_EQ(Backend->Observations().DeviceOpens, 2U);
            EXPECT_EQ(Backend->Observations().SuccessfulSubmissions, 0U);
        }

        if (const auto removed = graphics.RemoveInstance(Scene, Second); !removed)
        {
            return std::unexpected(removed.error());
        }
        const auto texture = graphics.LoadTexture(Scene, "new");
        if (!texture)
        {
            return std::unexpected(texture.error());
        }
        const auto material = graphics.CreateMaterial(Scene, *texture);
        if (!material)
        {
            return std::unexpected(material.error());
        }
        const auto oldMaterial = std::exchange(Desc.Material, *material);
        EXPECT_TRUE(graphics.AddInstance(Scene, Desc));
        EXPECT_TRUE(graphics.UpdateInstance(Scene, First, Desc));
        EXPECT_TRUE(graphics.Release(Scene, oldMaterial));
        EXPECT_TRUE(graphics.Release(Scene, OldTexture));
        EXPECT_EQ(Backend->Observations().TextureLoads, 2U);
        EXPECT_EQ(Backend->Observations().DeviceOpens, 2U);

        if (const auto reopened = graphics.ReopenGraphics(); !reopened)
        {
            return std::unexpected(reopened.error());
        }
        EXPECT_EQ(Backend->Observations().DeviceOpens, 3U);
        EXPECT_EQ(Backend->Observations().MeshLoads, 3U);
        EXPECT_EQ(Backend->Observations().TextureLoads, 3U);
        EXPECT_EQ(graphics.PresentScene(Scene, view, {}), FrameResult::kPresentRequested);
        return app::LoopControl::kStop;
    }

private:
    [[nodiscard]] Result<app::LoopControl> FailReopen(app::GraphicsContext& graphics) noexcept
    {
        const auto scene = graphics.CreateScene();
        if (!scene)
        {
            return std::unexpected(scene.error());
        }
        Scene = *scene;
        const auto mesh = graphics.LoadMesh(Scene, "mesh");
        const auto texture = graphics.LoadTexture(Scene, "old");
        if (!mesh || !texture)
        {
            return std::unexpected(mesh ? texture.error() : mesh.error());
        }
        OldTexture = *texture;
        const auto material = graphics.CreateMaterial(Scene, OldTexture);
        if (!material)
        {
            return std::unexpected(material.error());
        }
        Desc = {.Mesh = *mesh, .Material = *material, .World = kIdentity};
        const auto first = graphics.AddInstance(Scene, Desc);
        const auto second = graphics.AddInstance(Scene, Desc);
        if (!first || !second)
        {
            return std::unexpected(first ? second.error() : first.error());
        }
        First = *first;
        Second = *second;

        Backend->Controls().FailTextureMember = "Textures/old";
        const auto reopened = graphics.ReopenGraphics();
        EXPECT_FALSE(reopened);
        if (reopened)
        {
            return app::LoopControl::kStop;
        }
        RecoveryFailure = reopened.error();
        EXPECT_EQ(GetRendererCause(reopened.error()), RendererError::kInvalidAsset);
        EXPECT_EQ(Backend->Observations().MeshLoads, 2U);
        EXPECT_EQ(Backend->Observations().MeshReleases, 2U);
        EXPECT_EQ(Backend->Observations().TextureReleases, 2U);
        return app::LoopControl::kContinue;
    }

    static constexpr MeshTransform kIdentity{.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    FakeFrameBackend* Backend;
    unsigned Frames{};
    SceneId Scene;
    InstanceDesc Desc;
    InstanceId First;
    InstanceId Second;
    TextureId OldTexture;
    std::optional<Error> RecoveryFailure;
};

TEST(SceneRecovery, PausedWorldKeepsLatestPose)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    const std::array queries{ecs::QueryEcsModule, test::QueryTestRenderer, test::QueryTestBridge};
    engine::HostStartupConfig config;
    config.AdditionalResidentQueries = queries;
    config.Logging.Enabled = log::OutputMask::kNone;
    ASSERT_TRUE(host.Start(config, report));
    const auto access = AcquireRenderer(host);
    ASSERT_TRUE(access);
    auto session = access->TryBorrow();
    ASSERT_TRUE(session);
    const RendererOpenDesc open{.AssetFiles = {{"panel", "Meshes/panel"}, {"wall", "Textures/wall"}}};
    ASSERT_TRUE((*session)->Open(open));
    test::View view;
    ASSERT_NO_FATAL_FAILURE(test::CreateView(host, report, **session, view));
    {
        app::detail::GraphicsApplication graphics(**session, open);
        app::GameEntry entry(std::make_unique<test::DocumentGame>(view));
        const auto drawable = TestWindow{}.Poll();
        if (!drawable || !*drawable)
        {
            FAIL() << "测试视图未就绪";
        }
        const auto panel = view.World->Native().entity().set(
            scene::SceneRenderable{.Mesh = {.Value = "panel"}, .Material = {.Value = "wall"}});
        auto& backend = RendererSessionTestAccess::FakeBackend(**session);
        scene::AffineTransform pose;
        for (unsigned frame = 0; frame < 60; ++frame)
        {
            pose.Elements.at(12) = frame / 64.0;
            panel.set(scene::SceneSpatial{.Local = pose, .Origin = {}});
            backend.FailNext(RendererStage::kScene, RendererError::kAssetUploadFailed,
                             {.Source = NativeErrorSourceId{81}, .Value = -1});
            ASSERT_TRUE(graphics.Frame(entry, **drawable));
        }
        const auto presentsWhileIncomplete =
            std::ranges::count(backend.Observations().Events, BackendCall::kPresent, &BackendEvent::Call);
        EXPECT_EQ(presentsWhileIncomplete, 0);
        ASSERT_TRUE(graphics.Frame(entry, **drawable));
        EXPECT_EQ(backend.Observations().SuccessfulSubmissions, 1U);
        const auto* records = RendererSessionTestAccess::Scenes(**session).Find(view.Scene);
        ASSERT_TRUE(records && records->SyncComplete);
        std::vector<float> resumedPose;
        records->Instances.Visit([&](auto, const auto& instance)
                                 { resumedPose.push_back(instance.World.Elements.at(12)); });
        EXPECT_EQ(resumedPose, std::vector{static_cast<float>(pose.Elements.at(12))});
    }
    view.Bridge.Release();
    view.World.Release();
    EXPECT_TRUE(host.BeginCloseScope(view.Scope, report));
    EXPECT_TRUE(host.TryFinishCloseScope(view.Scope, report));
    EXPECT_TRUE((*session)->Close());
    session->Release();
    EXPECT_TRUE(host.BeginShutdown(report));
    EXPECT_TRUE(host.TryFinishShutdown(report));
}

TEST(SceneRecovery, FailureCanBeHandledAcrossFrameCallbacks)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    backend->Controls().MeshLayout = {
        .IndexCount = 3,
        .VertexCount = 3,
        .Ranges = {{.FirstIndex = 0, .IndexCount = 3}},
    };
    TestWindow window;
    app::GameEntry entry(std::make_unique<RecoveryGame>(*backend));

    testing::internal::CaptureStderr();
    const auto completed = app::detail::RunGraphicsSession(
        session, window, entry,
        {.AssetFiles = {{"mesh", "Meshes/shared"}, {"old", "Textures/old"}, {"new", "Textures/new"}}});
    const auto diagnostic = testing::internal::GetCapturedStderr();
    EXPECT_TRUE(completed);
    EXPECT_NE(diagnostic.find("old"), std::string::npos);
    EXPECT_NE(diagnostic.find("invalid"), std::string::npos);
    EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 1U);
}

constexpr NativeErrorCode kNativeDeviceLost{.Source = NativeErrorSourceId{7}, .Value = -61};
constexpr auto kDeviceLost = MakeRendererError(RendererStage::kSubmit, RendererError::kDeviceLost, kNativeDeviceLost);

enum class DeviceLossPoint : std::uint8_t
{
    kPresent,
    kBeforeRetire,
    kDuringRetire,
    kDuringClose,
};

class DeviceLostGame final
{
public:
    DeviceLostGame(FakeFrameBackend& backend, unsigned& frames, DeviceLossPoint lossPoint = DeviceLossPoint::kPresent)
        : Backend(&backend)
        , Frames(&frames)
        , LossPoint(lossPoint)
    {
    }

    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        switch (++*Frames)
        {
        case 1:
            EXPECT_EQ(graphics.Present({}), FrameResult::kPresentRequested);
            return app::LoopControl::kContinue;
        case 2:
            if (LossPoint != DeviceLossPoint::kPresent)
            {
                switch (LossPoint)
                {
                case DeviceLossPoint::kBeforeRetire:
                    Backend->Controls().LostBeforeDrain = kNativeDeviceLost;
                    break;
                case DeviceLossPoint::kDuringRetire:
                    Backend->Controls().LostDuringRetire = kNativeDeviceLost;
                    Backend->Controls().LostDuringClose =
                        NativeErrorCode{.Source = NativeErrorSourceId{8}, .Value = -62};
                    break;
                case DeviceLossPoint::kDuringClose:
                    Backend->Controls().LostDuringClose = kNativeDeviceLost;
                    break;
                case DeviceLossPoint::kPresent:
                    break;
                }
                const auto expected =
                    MakeRendererError(RendererStage::kDrain, RendererError::kDeviceLost, kNativeDeviceLost);
                ExpectLost(graphics.ReopenGraphics(), expected);
                ExpectLost(graphics.Present({}), expected);
                return app::LoopControl::kContinue;
            }
            Backend->Controls().NextPresentError = kDeviceLost;
            ExpectLost(graphics.Present({}));
            ExpectLost(graphics.ReopenGraphics());
            ExpectLost(graphics.Present({}));
            return app::LoopControl::kContinue;
        default:
            ADD_FAILURE() << "The host ran another frame after device loss";
            return app::LoopControl::kStop;
        }
    }

private:
    static void ExpectLost(const auto& result, Error expected = kDeviceLost)
    {
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error(), expected);
    }
    FakeFrameBackend* Backend;
    unsigned* Frames;
    DeviceLossPoint LossPoint;
};

TEST(SceneRecovery, DeviceLostStopsHostEvenWhenGameContinues)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    TestWindow window;
    unsigned frames{};
    app::GameEntry entry(std::make_unique<DeviceLostGame>(*backend, frames));

    const auto completed = app::detail::RunGraphicsSession(session, window, entry);
    ASSERT_FALSE(completed);
    EXPECT_EQ(completed.error(), kDeviceLost);
    EXPECT_EQ(frames, 2U);
    EXPECT_EQ(backend->Observations().DeviceOpens, 1U);
    EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 2U);
}

TEST(SceneRecovery, ReopenChecksOldDeviceBeforeOpeningReplacement)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    TestWindow window;
    unsigned frames{};
    app::GameEntry entry(std::make_unique<DeviceLostGame>(*backend, frames, DeviceLossPoint::kBeforeRetire));

    const auto completed = app::detail::RunGraphicsSession(session, window, entry);
    ASSERT_FALSE(completed);
    EXPECT_EQ(completed.error(),
              MakeRendererError(RendererStage::kDrain, RendererError::kDeviceLost, kNativeDeviceLost));
    EXPECT_EQ(frames, 2U);
    EXPECT_EQ(backend->Observations().DeviceOpens, 1U);
    EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 1U);
}

TEST(SceneRecovery, ReopenStopsIfOldDeviceIsLostDuringDrain)
{
    for (const auto point : {DeviceLossPoint::kDuringRetire, DeviceLossPoint::kDuringClose})
    {
        FakeFrameBackend* backend{};
        auto session = RendererSessionTestAccess::Make(backend);
        TestWindow window;
        unsigned frames{};
        app::GameEntry entry(std::make_unique<DeviceLostGame>(*backend, frames, point));

        const auto completed = app::detail::RunGraphicsSession(session, window, entry);
        EXPECT_FALSE(completed);
        if (!completed)
        {
            EXPECT_EQ(completed.error(),
                      MakeRendererError(RendererStage::kDrain, RendererError::kDeviceLost, kNativeDeviceLost));
        }
        EXPECT_EQ(frames, 2U);
        EXPECT_EQ(backend->Observations().DeviceOpens, 1U);
        EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 1U);
        const auto& events = backend->Observations().Events;
        EXPECT_EQ(std::ranges::count(events, BackendCall::kRetireSurface, &BackendEvent::Call), 1);
        EXPECT_EQ(std::ranges::count(events, BackendCall::kClose, &BackendEvent::Call), 1);
    }
}

class StickyFrameFailureGame final
{
public:
    StickyFrameFailureGame(FakeFrameBackend& backend, app::LoopControl handled)
        : Backend(&backend)
        , Handled(handled)
    {
    }

    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (std::exchange(Entered, true))
        {
            ADD_FAILURE() << "The host ran another callback after a sticky frame error";
            return app::LoopControl::kStop;
        }
        const auto scene = graphics.CreateScene();
        if (!scene)
        {
            return std::unexpected(scene.error());
        }
        const auto texture = graphics.LoadTexture(*scene, "old");
        if (!texture)
        {
            return std::unexpected(texture.error());
        }

        Backend->FailNext(RendererStage::kAcquire, RendererError::kNativeFailure, kNativeDeviceLost);
        const auto presented = graphics.Present({});
        EXPECT_FALSE(presented);
        Backend->Controls().FailTextureMember = "Textures/old";
        const auto reopened = graphics.ReopenGraphics();
        EXPECT_FALSE(reopened);
        if (!reopened)
        {
            EXPECT_EQ(GetRendererCause(reopened.error()), RendererError::kInvalidAsset);
        }
        return Handled;
    }

private:
    FakeFrameBackend* Backend;
    app::LoopControl Handled;
    bool Entered{};
};

TEST(SceneRecovery, FailedResourceRecoveryPreservesStickyFrameFailure)
{
    for (const auto handled : {app::LoopControl::kContinue, app::LoopControl::kStop})
    {
        FakeFrameBackend* backend{};
        auto session = RendererSessionTestAccess::Make(backend);
        TestWindow window;
        app::GameEntry entry(std::make_unique<StickyFrameFailureGame>(*backend, handled));

        const auto completed =
            app::detail::RunGraphicsSession(session, window, entry, {.AssetFiles = {{"old", "Textures/old"}}});
        ASSERT_FALSE(completed);
        EXPECT_EQ(completed.error(),
                  MakeRendererError(RendererStage::kAcquire, RendererError::kNativeFailure, kNativeDeviceLost));
        EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 0U);
    }
}

TEST(Application, RefusedReopenPreservesAttachment)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    app::detail::DesktopSurface surface(session);
    const app::detail::Drawable drawable{
        .Surface = NativeSurface{WaylandSurface{}},
        .Size = {.Width = 800, .Height = 600},
    };
    ASSERT_TRUE(surface.Sync(drawable, 1));
    const auto attached = surface.Attached();
    Status result;
    std::thread worker([&] { result = surface.Reopen({}); });
    worker.join();
    ASSERT_FALSE(result);
    EXPECT_EQ(GetRendererCause(result.error()), RendererError::kWrongThread);
    EXPECT_EQ(surface.Attached(), attached);
    ASSERT_TRUE(surface.Sync(drawable, 1));
    EXPECT_EQ(session.Present({}), FrameResult::kPresentRequested);
    ASSERT_TRUE(surface.Retire());
    ASSERT_TRUE(session.Close());
}

TEST(Application, DrawableRestorationResumesSameGame)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    RestoredWindow window;
    unsigned starts{};
    app::GameEntry entry(std::make_unique<RestoredGame>(starts));
    ASSERT_TRUE(entry.Start("TestGame", {}));

    ASSERT_TRUE(app::detail::RunGraphicsSession(session, window, entry));

    EXPECT_EQ(starts, 1U);
    EXPECT_EQ(window.Polls, 3U);
    EXPECT_EQ(window.Waits, 1U);
    EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 2U);
    const auto& events = backend->Observations().Events;
    EXPECT_EQ(std::ranges::count(events, BackendCall::kRetireSurface, &BackendEvent::Call), 2);
}

class MobileSurfaceBackend final : public FakeFrameBackend
{
public:
    [[nodiscard]] Status Attach(NativeSurface surface, PixelSize size) noexcept override
    {
        LastSize = size;
        return FakeFrameBackend::Attach(surface, size);
    }

    [[nodiscard]] Status RetireSurface() noexcept override
    {
        if (ObservedSession != nullptr && Order.empty() && RendererSessionTestAccess::IsPaused(*ObservedSession))
        {
            Order.emplace_back("pause");
        }
        const auto retired = FakeFrameBackend::RetireSurface();
        Order.emplace_back(retired ? "detach-ok" : "detach-busy");
        return retired;
    }

    static RendererSession Create(MobileSurfaceBackend*& observer)
    {
        auto backend = std::make_unique<MobileSurfaceBackend>();
        observer = backend.get();
        return RendererSessionTestAccess::Make(std::move(backend));
    }

    PixelSize LastSize{};
    const RendererSession* ObservedSession{};
    std::vector<std::string> Order;
};

class MobileSurface : public testing::Test
{
protected:
    struct Rig
    {
        MobileSurfaceBackend* Backend{};
        RendererSession Session = MobileSurfaceBackend::Create(Backend);
        app::detail::GraphicsApplication Application{Session, {}};
        unsigned WorldStarts{};
        app::GameEntry Entry{std::make_unique<RestoredGame>(WorldStarts)};
        int WindowHandle{};
        app::detail::Drawable First{
            .Surface = NativeSurface{MetalSurface{.View = &WindowHandle, .Layer = &WindowHandle}},
            .Size = {.Width = 800, .Height = 600},
        };
    };

    void SetUp() override
    {
        ASSERT_TRUE(State.Entry.Start("TestGame", {}));
        ASSERT_TRUE(State.Application.Open());
    }

    void TearDown() override
    {
        if (!State.Session.DeviceLostError())
        {
            EXPECT_TRUE(State.Application.Close());
        }
    }

    [[nodiscard]] Rig& Data() noexcept { return State; }

    [[nodiscard]] auto Detaches() const
    {
        return std::ranges::count(State.Backend->Observations().Events, BackendCall::kRetireSurface,
                                  &BackendEvent::Call);
    }

private:
    Rig State;
};

TEST_F(MobileSurface, RetiresBeforeCallbackReturns)
{
    auto& rig = Data();
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, rig.First, 1));
    rig.Backend->ObservedSession = &rig.Session;
    rig.Backend->Controls().NextRetireError = MakeRendererError(RendererStage::kDrain, RendererError::kBusy);
    ASSERT_TRUE(rig.Application.RetireDrawable(1));
    auto& order = rig.Backend->Order;
    order.emplace_back("return");
    EXPECT_EQ(order, (std::vector<std::string>{"pause", "detach-busy", "detach-ok", "return"}));
    EXPECT_EQ(Detaches(), 2);
    EXPECT_FALSE(rig.Application.GetSurface().Attached().IsValid());
    EXPECT_EQ(rig.Session.Present({}), FrameResult::kSkipped);
}

TEST_F(MobileSurface, IgnoresStaleWork)
{
    auto& rig = Data();
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, rig.First, 1));
    const auto firstAttachment = rig.Application.GetSurface().Attached();
    ASSERT_TRUE(rig.Application.RetireDrawable(1));
    auto second = rig.First;
    second.Size = {.Width = 1200, .Height = 900};
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, second, 2));
    const auto secondAttachment = rig.Application.GetSurface().Attached();
    EXPECT_NE(firstAttachment, secondAttachment);

    const auto drawsBefore = rig.Backend->Observations().SuccessfulSubmissions;
    const auto detachesBefore = Detaches();
    ASSERT_TRUE(rig.Application.Sync(rig.First, 1));
    EXPECT_EQ(rig.Backend->LastSize.Width, second.Size.Width);
    EXPECT_EQ(rig.Backend->LastSize.Height, second.Size.Height);
    EXPECT_EQ(rig.Application.GetSurface().Attached(), secondAttachment);
    EXPECT_EQ(rig.Application.Frame(rig.Entry, rig.First, 1), app::LoopControl::kContinue);
    EXPECT_EQ(rig.Backend->Observations().SuccessfulSubmissions, drawsBefore);
    ASSERT_TRUE(rig.Application.RetireDrawable(1));
    EXPECT_EQ(Detaches(), detachesBefore);
    EXPECT_EQ(rig.WorldStarts, 1U);
}

TEST_F(MobileSurface, PauseWithoutTerm)
{
    auto& rig = Data();
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, rig.First, 1));
    const auto firstAttachment = rig.Application.GetSurface().Attached();
    auto paused = rig.First;
    paused.Size = {};
    ASSERT_TRUE(rig.Application.Sync(paused, 1));
    EXPECT_FALSE(rig.Application.GetSurface().Attached().IsValid());
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, rig.First, 1));
    EXPECT_GT(rig.Application.GetSurface().Attached(), firstAttachment);
    EXPECT_EQ(rig.WorldStarts, 1U);
}

TEST_F(MobileSurface, RetiresBeforeAnyAttachment)
{
    auto& rig = Data();
    ASSERT_TRUE(rig.Application.RetireDrawable(1));
    EXPECT_EQ(rig.Application.Frame(rig.Entry, rig.First, 1), app::LoopControl::kContinue);
    EXPECT_EQ(rig.Backend->Observations().SuccessfulSubmissions, 0U);
    EXPECT_EQ(Detaches(), 0);
    ASSERT_TRUE(rig.Application.RetireDrawable(1));
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, rig.First, 2));
    EXPECT_EQ(rig.Backend->Observations().SuccessfulSubmissions, 1U);
}

TEST_F(MobileSurface, DeviceLossClosesBeforeReturning)
{
    auto& rig = Data();
    ASSERT_TRUE(rig.Application.Frame(rig.Entry, rig.First, 1));
    rig.Backend->Controls().LostDuringRetire = kNativeDeviceLost;
    const auto retired = rig.Application.RetireDrawable(1);
    ASSERT_FALSE(retired);
    EXPECT_EQ(retired.error(), MakeRendererError(RendererStage::kDrain, RendererError::kDeviceLost, kNativeDeviceLost));
    EXPECT_FALSE(rig.Application.GetSurface().Attached().IsValid());
    EXPECT_EQ(std::ranges::count(rig.Backend->Observations().Events, BackendCall::kClose, &BackendEvent::Call), 1);
    ASSERT_TRUE(rig.Application.RetireDrawable(1));
    EXPECT_EQ(Detaches(), 1);
}

class DestroyWhileWaitingWindow final : public app::detail::DesktopWindow
{
public:
    [[nodiscard]] Result<std::optional<app::detail::Drawable>> Poll() noexcept override
    {
        if (Destroyed)
        {
            return std::nullopt;
        }
        return app::detail::Drawable{.Surface = NativeSurface{AndroidSurface{}}, .Size = {}};
    }

    [[nodiscard]] Status WaitForEvent() noexcept override
    {
        Destroyed = true;
        return RetireDrawable(NativeGeneration());
    }

    bool Destroyed{};
};

TEST_F(MobileSurface, DestroyWhileWaiting)
{
    auto& rig = Data();
    ASSERT_TRUE(rig.Application.Close());
    DestroyWhileWaitingWindow window;
    ASSERT_TRUE(app::detail::RunGraphicsSession(rig.Session, window, rig.Entry));
    EXPECT_TRUE(window.Destroyed);
    EXPECT_EQ(rig.Backend->Observations().SuccessfulSubmissions, 0U);
    EXPECT_EQ(Detaches(), 0);
}

class NoDeviceGame final
{
public:
    explicit NoDeviceGame(unsigned& steps) noexcept
        : Steps(&steps)
    {
    }

    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}

    [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle handle) noexcept
    {
        const auto access = ecs::AcquireWorld(host, handle);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        const auto world = access->TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        (*world)
            ->Native()
            .system("ObserveNoDeviceInput")
            .kind(EcsOnUpdate)
            .run(
                [simulation = &**world, steps = Steps](auto&)
                {
                    ++*steps;
                    const auto input = app::ReadSimulationInput(*simulation);
                    ASSERT_TRUE(input && input->Actions);
                    EXPECT_TRUE(input->Actions->RawEvents().empty());
                });
        return {};
    }

    [[nodiscard]] static Result<app::LoopControl> Frame(app::GraphicsContext& /*graphics*/) noexcept
    {
        return app::LoopControl::kStop;
    }

private:
    unsigned* Steps;
};

TEST(Application, NoDeviceStillAdvances)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    TestWindow window;
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    unsigned steps{};
    app::GameEntry entry(std::make_unique<NoDeviceGame>(steps));
    ASSERT_TRUE(entry.Start("TestGame", {}));
    ASSERT_TRUE(entry.StartWorld(host, scene::SceneRecipe{}));

    ASSERT_TRUE(app::detail::RunGraphicsSession(session, window, entry));

    EXPECT_EQ(steps, 1U);
}

TEST(Application, FrameFailureRetiresSurfaceBeforeReturning)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    constexpr NativeErrorCode kSubmitFailure{.Source = NativeErrorSourceId{7}, .Value = -61};
    backend->FailNext(RendererStage::kSubmit, RendererError::kNativeFailure, kSubmitFailure);
    TestWindow window;

    app::GameEntry fixture(std::make_unique<app::detail::FixtureGame>());
    const auto completed = app::detail::RunGraphicsSession(session, window, fixture);
    ASSERT_FALSE(completed);
    const auto error = completed.error();
    EXPECT_EQ(error.Domain(), kRendererErrorDomain);
    EXPECT_EQ(GetRendererStage(error), RendererStage::kSubmit);
    EXPECT_EQ(GetRendererCause(error), RendererError::kNativeFailure);
    EXPECT_EQ(error.Native(), kSubmitFailure);
    const auto& events = backend->Observations().Events;
    ASSERT_EQ(events.size(), 6U);
    EXPECT_EQ(events.at(4).Call, BackendCall::kRetireSurface);
    EXPECT_EQ(events.at(5).Call, BackendCall::kClose);
    EXPECT_TRUE(session.Close());
}

TEST(Application, ReopenUsesProjectQuad)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    TestWindow window;
    constexpr IndexedQuad kQuad{.Indices = {0, 1, 2, 0, 2, 3}};
    app::gDrawIndexed = true;
    app::GameEntry fixture(std::make_unique<app::detail::FixtureGame>(&kQuad));
    const auto completed = app::detail::RunGraphicsSession(session, window, fixture);
    app::gDrawIndexed = false;
    ASSERT_TRUE(completed);
    EXPECT_EQ(backend->Observations().QuadOpens, 2U);
    EXPECT_EQ(backend->Observations().IndexedSubmissions, 1U);
    const auto& transform = backend->Observations().LastTransform;
    if (!transform)
    {
        FAIL() << "No transform reached the backend";
    }
    EXPECT_EQ(transform->Elements.at(12), 0.5F);
}

TEST(Application, InvalidTriangleCanBeCorrectedInSameFrame)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    TestWindow window;
    app::gTriangleBackend = backend;
    app::GameEntry fixture(std::make_unique<app::detail::FixtureGame>());
    const auto completed = app::detail::RunGraphicsSession(session, window, fixture);
    app::gTriangleBackend = nullptr;

    ASSERT_TRUE(completed);
    EXPECT_EQ(backend->Observations().SuccessfulSubmissions, 1U);
    const auto& submitted = backend->Observations().LastTriangle;
    if (!submitted)
    {
        FAIL() << "No triangle reached the backend";
    }
    for (std::size_t index = 0; index < app::kVertices.size(); ++index)
    {
        const auto& actual = submitted->at(index);
        const auto& expected = app::kVertices.at(index);
        EXPECT_EQ(actual.X, expected.X);
        EXPECT_EQ(actual.Y, expected.Y);
        EXPECT_EQ(actual.Color.R, expected.Color.R);
        EXPECT_EQ(actual.Color.G, expected.Color.G);
        EXPECT_EQ(actual.Color.B, expected.Color.B);
        EXPECT_EQ(actual.Color.A, expected.Color.A);
    }
}
} // namespace
} // namespace pg::renderer::detail
