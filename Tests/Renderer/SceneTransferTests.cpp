#include "FakeFrameBackend.h"
#include "NativeSurface.h"
#include "SceneTransfers.h"

#include <Error.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>

namespace pg::renderer::detail
{
namespace
{
constexpr SurfaceId kSurface{17};
constexpr NativeErrorCode kNativeFault{.Source = NativeErrorSourceId{72}, .Value = -106};
constexpr RenderView kView{.WorldToClip = {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};

struct Releases
{
    std::size_t Count{};
    std::thread::id Thread;

    [[nodiscard]] InputPin Pin() noexcept
    {
        return {this, [](Releases* target)
                {
                    ++target->Count;
                    target->Thread = std::this_thread::get_id();
                }};
    }
};

struct Rig
{
    FakeFrameBackend* Backend{};
    RendererSession Session = RendererSessionTestAccess::Make(Backend);
    SceneId Scene;

    [[nodiscard]] static RendererOpenDesc Files()
    {
        return {.AssetFiles = {{"mesh", "Meshes/a.bin"}, {"texture", "Textures/b.tex"}}};
    }

    void Open()
    {
        ASSERT_TRUE(Session.Open(Files()));
        const auto scene = Session.CreateScene();
        ASSERT_TRUE(scene);
        Scene = *scene;
    }

    void Populate(Releases& destroyed)
    {
        ASSERT_NO_FATAL_FAILURE(Open());
        ASSERT_TRUE(Session.Attach(kSurface, NativeSurface{WaylandSurface{}}, {.Width = 640, .Height = 480}));
        Backend->Controls().MeshLayout = {.IndexCount = 3, .VertexCount = 3, .Ranges = {{.IndexCount = 3}}};
        Backend->Controls().TextureAllocation = destroyed.Pin();
        const auto mesh = Session.LoadMesh(Scene, "mesh");
        const auto texture = Session.LoadTexture(Scene, "texture");
        ASSERT_TRUE(mesh);
        ASSERT_TRUE(texture);
        const auto material = Session.CreateMaterial(Scene, *texture);
        ASSERT_TRUE(material);
        ASSERT_TRUE(Session.AddInstance(Scene, {.Mesh = *mesh, .Material = *material, .World = kView.WorldToClip}));
    }
};

TEST(SceneTransfers, OldEpochAndDuplicate)
{
    Releases oldInput;
    Releases newInput;
    Rig rig;
    ASSERT_NO_FATAL_FAILURE(rig.Open());
    auto& backend = *rig.Backend;
    backend.Controls().UploadInput = oldInput.Pin();
    ASSERT_TRUE(rig.Session.LoadTexture(rig.Scene, "texture"));
    ASSERT_EQ(backend.Observations().Uploads.size(), 1U);
    const auto first = backend.Observations().Uploads.front();
    EXPECT_EQ(first.DeviceGeneration, rig.Session.OverlayDeviceGeneration());
    const auto events = backend.Work().Notifications();
    BackendGate read;
    std::jthread worker(
        [&]
        {
            read.Pause();
            events->ReadEnded(first);
            events->ReadEnded(first);
        });
    EXPECT_TRUE(read.Entered.try_acquire_for(BackendGate::kDeadline));
    backend.Controls().UploadInput = newInput.Pin();
    ASSERT_TRUE(rig.Session.Reopen(Rig::Files()));
    EXPECT_EQ(oldInput.Count, 0U);
    ASSERT_EQ(backend.Observations().Uploads.size(), 2U);
    const auto next = backend.Observations().Uploads.back();
    EXPECT_EQ(next.Serial, first.Serial);
    EXPECT_GT(next.DeviceGeneration, first.DeviceGeneration);
    EXPECT_EQ(next.DeviceGeneration, rig.Session.OverlayDeviceGeneration());
    read.Resume.release();
    worker.join();
    EXPECT_TRUE(read.Resumed);
    EXPECT_EQ(oldInput.Count, 0U);
    EXPECT_EQ(rig.Session.Present({}), FrameResult::kSkipped);
    EXPECT_EQ(oldInput.Count, 1U);
    EXPECT_EQ(oldInput.Thread, std::this_thread::get_id());
    EXPECT_EQ(newInput.Count, 0U);
    events->ReadEnded(next);
    EXPECT_TRUE(rig.Session.Close());
    EXPECT_EQ(newInput.Count, 1U);
}

TEST(SceneTransfers, TwoQueues)
{
    Releases destroyed;
    Rig rig;
    ASSERT_NO_FATAL_FAILURE(rig.Populate(destroyed));
    const auto generation = rig.Session.OverlayDeviceGeneration();
    const QueueUse graphics{.DeviceGeneration = generation, .Queue = 0, .Value = 42};
    const QueueUse copy{.DeviceGeneration = generation, .Queue = 1, .Value = 6};
    auto& script = rig.Backend->Controls();
    script.Submissions = {{.DeviceGeneration = generation, .Queue = 0, .Value = 39}, copy};
    ASSERT_EQ(rig.Session.PresentScene(rig.Scene, kView, {}), FrameResult::kPresentRequested);
    script.Submissions = {graphics};
    ASSERT_EQ(rig.Session.PresentScene(rig.Scene, kView, {}), FrameResult::kPresentRequested);
    ASSERT_TRUE(rig.Session.DestroyScene(rig.Scene));
    EXPECT_FALSE(rig.Session.PresentScene(rig.Scene, kView, {}));
    const auto events = rig.Backend->Work().Notifications();
    std::jthread(
        [events, generation, copy]
        {
            events->Complete(copy);
            events->Complete(copy);
            events->Complete({.DeviceGeneration = generation - 1, .Queue = 0, .Value = 42});
            events->Complete({.DeviceGeneration = generation, .Queue = 0, .Value = 41});
            events->Complete({.DeviceGeneration = generation, .Queue = 0, .Value = 37});
        })
        .join();
    for (int i = 0; i < 64; ++i)
    {
        EXPECT_EQ(rig.Session.Present({}), FrameResult::kPresentRequested);
    }
    EXPECT_EQ(destroyed.Count, 0U);
    auto closing = rig.Session.Close();
    ASSERT_FALSE(closing);
    EXPECT_TRUE(IsSurfaceRetirementPending(closing.error()));
    EXPECT_EQ(destroyed.Count, 0U);
    std::jthread([events, graphics] { events->Complete(graphics); }).join();
    EXPECT_EQ(destroyed.Count, 0U);
    ASSERT_TRUE(rig.Session.Close());
    EXPECT_EQ(destroyed.Count, 1U);
    EXPECT_EQ(destroyed.Thread, std::this_thread::get_id());
}

TEST(SceneTransfers, RecordedBeforeRemoval)
{
    for (const bool revoke : {false, true})
    {
        Releases destroyed;
        Rig rig;
        ASSERT_NO_FATAL_FAILURE(rig.Populate(destroyed));
        auto& backend = *rig.Backend;
        const QueueUse use{.DeviceGeneration = rig.Session.OverlayDeviceGeneration(), .Queue = 2, .Value = 7};
        backend.Controls().Submissions = {use};
        backend.Controls().AfterRecord = [&]
        {
            EXPECT_TRUE(rig.Session.DestroyScene(rig.Scene));
            backend.Work().Collect();
            EXPECT_EQ(destroyed.Count, 0U);
            if (revoke)
            {
                rig.Session.RequestDetach(kSurface);
            }
        };
        EXPECT_EQ(rig.Session.PresentScene(rig.Scene, kView, {}),
                  revoke ? FrameResult::kReattach : FrameResult::kPresentRequested);
        backend.Work().Collect();
        EXPECT_EQ(destroyed.Count, revoke ? 1U : 0U);
        if (!revoke)
        {
            backend.Work().Complete(use);
        }
        ASSERT_TRUE(rig.Session.Close());
        EXPECT_EQ(destroyed.Count, 1U);
    }
}

TEST(SceneTransfers, CancelDuringClose)
{
    Releases input;
    std::shared_ptr<TransferNotifications> events;
    UploadKey key;
    {
        Rig rig;
        ASSERT_NO_FATAL_FAILURE(rig.Open());
        rig.Backend->Controls().UploadInput = input.Pin();
        ASSERT_TRUE(rig.Session.LoadTexture(rig.Scene, "texture"));
        events = rig.Backend->Work().Notifications();
        key = rig.Backend->Observations().Uploads.at(0);
        const auto closing = rig.Session.Close();
        ASSERT_FALSE(closing);
        EXPECT_TRUE(IsSurfaceRetirementPending(closing.error()));
        EXPECT_GT(rig.Backend->Observations().Cancellations, 0U);
        EXPECT_FALSE(rig.Session.CreateScene());
        EXPECT_FALSE(rig.Session.Reopen({}));
        EXPECT_EQ(input.Count, 0U);
        std::jthread([events, key] { events->ReadEnded(key); }).join();
        EXPECT_EQ(input.Count, 0U);
        ASSERT_TRUE(rig.Session.Close());
        EXPECT_EQ(input.Count, 1U);
        EXPECT_EQ(input.Thread, std::this_thread::get_id());
    }
    events->ReadEnded(key);
    EXPECT_EQ(input.Count, 1U);
}

TEST(SceneTransfers, RejectedBeforeDelivery)
{
    Releases input;
    Rig rig;
    ASSERT_NO_FATAL_FAILURE(rig.Open());
    rig.Backend->Controls().UploadInput = input.Pin();
    rig.Backend->Controls().RejectUpload = true;
    EXPECT_FALSE(rig.Session.LoadTexture(rig.Scene, "texture"));
    EXPECT_TRUE(rig.Session.Close());
    EXPECT_EQ(input.Count, 1U);
}

TEST(SceneTransfers, SubmissionErrorsPreserveActualWork)
{
    for (const bool submitted : {false, true})
    {
        Releases destroyed;
        Rig rig;
        ASSERT_NO_FATAL_FAILURE(rig.Populate(destroyed));
        const QueueUse use{.DeviceGeneration = rig.Session.OverlayDeviceGeneration(), .Queue = 1, .Value = 12};
        rig.Backend->Controls().Submissions = {use};
        if (submitted)
        {
            rig.Backend->Controls().AfterSubmitError =
                MakeRendererError(RendererStage::kSubmit, RendererError::kNativeFailure);
        }
        else
        {
            rig.Backend->FailNext(RendererStage::kSubmit, RendererError::kNativeFailure, kNativeFault);
        }
        EXPECT_FALSE(rig.Session.PresentScene(rig.Scene, kView, {}));
        if (submitted)
        {
            const auto pending = rig.Session.Close();
            ASSERT_FALSE(pending);
            EXPECT_TRUE(IsSurfaceRetirementPending(pending.error()));
            EXPECT_EQ(destroyed.Count, 0U);
            rig.Backend->Work().Complete(use);
        }
        const auto closed = rig.Session.Close();
        ASSERT_FALSE(closed);
        EXPECT_EQ(GetRendererCause(closed.error()), RendererError::kNativeFailure);
        EXPECT_EQ(destroyed.Count, 1U);
    }
}

TEST(SceneTransfers, DeviceLostInvalidatesGpuButNotInput)
{
    Releases input;
    Releases destroyed;
    Rig rig;
    rig.Backend->Controls().UploadInput = input.Pin();
    ASSERT_NO_FATAL_FAILURE(rig.Populate(destroyed));
    rig.Backend->Controls().Submissions = {
        {.DeviceGeneration = rig.Session.OverlayDeviceGeneration(), .Queue = 0, .Value = 5},
    };
    ASSERT_TRUE(rig.Session.PresentScene(rig.Scene, kView, {}));
    rig.Backend->Controls().LostBeforeDrain = kNativeFault;
    EXPECT_FALSE(rig.Session.Close());
    EXPECT_TRUE(rig.Session.DeviceLostError());
    EXPECT_EQ(input.Count, 0U);
    rig.Backend->Work().ReadEnded(rig.Backend->Observations().Uploads.at(0));
    const auto closed = rig.Session.Close();
    ASSERT_FALSE(closed);
    EXPECT_EQ(GetRendererCause(closed.error()), RendererError::kDeviceLost);
    EXPECT_EQ(destroyed.Count, 1U);
    EXPECT_EQ(input.Count, 1U);
}

TEST(SceneTransfers, GenerationAndRetirement)
{
    Releases destroyed;
    SceneTransfers work;
    constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
    EXPECT_FALSE(work.Open(0));
    ASSERT_TRUE(work.Open(kMax));
    EXPECT_FALSE(work.Open(kMax));
    EXPECT_FALSE(work.Open(1));
    const std::array uses{
        QueueUse{.DeviceGeneration = kMax, .Queue = 1, .Value = 8},
        QueueUse{.DeviceGeneration = kMax, .Queue = 1, .Value = 3},
    };
    EXPECT_TRUE(work.Retire(destroyed.Pin(), uses));
    work.Complete({.DeviceGeneration = kMax, .Queue = 1, .Value = 7});
    EXPECT_FALSE(work.Drain());
    EXPECT_EQ(destroyed.Count, 0U);
    work.Complete({.DeviceGeneration = kMax, .Queue = 1, .Value = 8});
    EXPECT_TRUE(work.Drain());
    EXPECT_EQ(destroyed.Count, 1U);
}

TEST(SceneTransfers, PinsRepresentOwnership)
{
    Releases input;
    SceneTransfers work;
    ASSERT_TRUE(work.Open(1));
    EXPECT_FALSE(work.Begin(InputPin(InputPin{}, &input)));
    const auto key = work.Begin(InputPin(input.Pin(), nullptr));
    ASSERT_TRUE(key);
    EXPECT_EQ(input.Count, 0U);
    work.ReadEnded(*key);
    EXPECT_TRUE(work.Drain());
    EXPECT_EQ(input.Count, 1U);
}

TEST(SceneTransfers, CollectsWhileSurfaceRetirementPending)
{
    Releases input;
    Rig rig;
    ASSERT_NO_FATAL_FAILURE(rig.Open());
    ASSERT_TRUE(rig.Session.Attach(kSurface, NativeSurface{WaylandSurface{}}, {.Width = 640, .Height = 480}));
    rig.Backend->Controls().UploadInput = input.Pin();
    ASSERT_TRUE(rig.Session.LoadTexture(rig.Scene, "texture"));
    const auto failure = MakeRendererError(RendererStage::kDrain, RendererError::kNativeFailure);
    rig.Backend->Controls().NextRetireError = failure;
    EXPECT_FALSE(rig.Session.Close());
    EXPECT_EQ(input.Count, 0U);
    rig.Backend->Work().ReadEnded(rig.Backend->Observations().Uploads.at(0));
    rig.Backend->Controls().NextRetireError = failure;
    EXPECT_FALSE(rig.Session.Close());
    EXPECT_EQ(input.Count, 1U);
    EXPECT_TRUE(rig.Session.Close());
}

TEST(SceneTransfers, RetiredAllocationCannotBeRecordedAgain)
{
    Releases oldAllocation;
    Releases replacement;
    SceneTransfers work;
    ASSERT_TRUE(work.Open(5));
    const auto first = work.Track(oldAllocation.Pin());
    const auto next = work.Track(replacement.Pin());
    ASSERT_TRUE(first);
    ASSERT_TRUE(next);
    const QueueUse graphics{.DeviceGeneration = 5, .Queue = 0, .Value = 8};
    {
        FrameCommands commands(work);
        ASSERT_TRUE(commands.Record(*first));
        work.Retire(*first);
        EXPECT_FALSE(commands.Record(*first));
        commands.Submitted(graphics);
    }
    work.Retire(*next);
    work.Collect();
    EXPECT_EQ(replacement.Count, 1U);
    EXPECT_EQ(oldAllocation.Count, 0U);
    work.Complete(graphics);
    EXPECT_TRUE(work.Drain());
    EXPECT_EQ(oldAllocation.Count, 1U);
}
} // namespace
} // namespace pg::renderer::detail
