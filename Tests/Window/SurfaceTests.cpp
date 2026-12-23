#include "../ECS/EcsHostFixture.h"
#include "../Renderer/FakeFrameBackend.h"
#include "DesktopDrawable.h"
#include "DesktopSurface.h"
#include "FrameBackend.h"
#include "NativeSurface.h"
#include "RequestQueue.h"
#include <EngineHost.h>
#include <Error.h>
#include <HostOperation.h>
#include <InputSystem.h>
#include <RendererTypes.h>
#include <Result.h>
#include <Window.h>
#include <WindowRequests.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <algorithm>
#include <expected>
#include <flecs.h>
#include <gtest/gtest.h>
#include <utility>

namespace pg::app::detail
{
namespace
{
using renderer::RendererError;
using renderer::RendererStage;
using renderer::detail::BackendCall;
using renderer::detail::BackendEvent;
using renderer::detail::FakeFrameBackend;
using renderer::detail::RendererSessionTestAccess;
constexpr NativeErrorCode kFault{.Source = NativeErrorSourceId{72}, .Value = -106};

Drawable Pixels(void* layer = nullptr)
{
    return {
        .Surface = renderer::NativeSurface{renderer::MetalSurface{.Layer = layer}},
        .Size = {.Width = 800, .Height = 600},
    };
}

TEST(DesktopSurface, SamePixelsNewHandle)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    DesktopSurface surface(session);
    surface.BindRequests(&queue);
    int layer{};
    ASSERT_TRUE(surface.Sync(Pixels(), 7));
    const auto first = surface.Attached();
    const auto request = endpoint.Submit(SetTitle{"late"});
    ASSERT_TRUE(request);
    const auto ready = queue.TakeReady();
    ASSERT_EQ(ready.size(), 1U);
    ASSERT_TRUE(queue.CanExecute(ready.front()));
    ASSERT_TRUE(surface.Sync(Pixels(&layer), 8));
    const auto second = surface.Attached();
    EXPECT_NE(first, second);
    EXPECT_EQ(request->State(), RequestState::kCanceled);
    const auto& events = backend->Observations().Events;
    ASSERT_GE(events.size(), 3U);
    EXPECT_EQ(events.at(events.size() - 2).Call, BackendCall::kRetireSurface);
    EXPECT_EQ(events.back().Call, BackendCall::kAttach);
    auto stale = Pixels();
    stale.Size.Width = 123;
    ASSERT_TRUE(surface.Sync(stale, 7));
    ASSERT_TRUE(surface.Retire(7));
    EXPECT_EQ(surface.Attached(), second);
    ASSERT_TRUE(surface.Sync(Pixels(&layer), 9));
    EXPECT_GT(surface.Attached(), second);
    backend->FailNext(RendererStage::kAttach, RendererError::kNativeFailure, kFault);
    EXPECT_FALSE(surface.Sync(Pixels(&layer), 10));
    EXPECT_FALSE(surface.Attached().IsValid());
    ASSERT_TRUE(surface.Sync(Pixels(&layer), 10));
    EXPECT_GT(surface.Attached(), renderer::SurfaceId{4});
    ASSERT_TRUE(surface.Retire(10));
    ASSERT_TRUE(surface.Sync(Pixels(&layer), 10));
    EXPECT_FALSE(surface.Attached().IsValid());
    ASSERT_TRUE(session.Close());
}

TEST(DesktopSurface, RetryPendingAttachRollback)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    DesktopSurface surface(session);
    backend->FailNext(RendererStage::kAttach, RendererError::kNativeFailure, kFault);
    backend->Controls().NextRetireError =
        renderer::MakeRendererError(RendererStage::kDrain, RendererError::kNativeFailure, kFault);
    const auto drawable = Pixels();
    const auto failed = surface.Sync(drawable, 1);
    ASSERT_FALSE(failed);
    EXPECT_TRUE(renderer::IsSurfaceRetirementPending(failed.error()));
    const auto borrowed = surface.Attached();
    ASSERT_TRUE(borrowed.IsValid());

    ASSERT_TRUE(surface.Sync(drawable, 1));
    EXPECT_GT(surface.Attached(), borrowed);
    const auto& events = backend->Observations().Events;
    ASSERT_GE(events.size(), 2U);
    EXPECT_EQ(events.at(events.size() - 2).Call, BackendCall::kRetireSurface);
    EXPECT_EQ(events.at(events.size() - 2).Surface, borrowed);
    EXPECT_EQ(events.back().Call, BackendCall::kAttach);
    EXPECT_TRUE(session.Close());
}

TEST(DesktopSurface, BusyCloseAndRecovery)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    backend->Controls().MeshLayout = {
        .IndexCount = 3,
        .VertexCount = 3,
        .Ranges = {{.FirstIndex = 0, .IndexCount = 3}},
    };
    const renderer::RendererOpenDesc desc{.AssetFiles = {{"mesh", "Meshes/shared"}}};
    ASSERT_TRUE(session.Open(desc));
    bool busy = true;
    DesktopSurface surface(session,
                           [&](renderer::SurfaceId id) -> Status
                           {
                               if (std::exchange(busy, false))
                               {
                                   return std::unexpected(
                                       renderer::MakeRendererError(RendererStage::kDrain, RendererError::kBusy));
                               }
                               return session.Detach(id);
                           });
    input::InputSystem input;
    unsigned worldStarts{};
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto game = host.CreateContext(report);
    ASSERT_TRUE(game);
    const auto scope = host.CreateWorld(*game, report);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    const auto world = access->TryBorrow();
    ASSERT_TRUE(world);
    const auto& native = (*world)->Native();
    native.system("StartGame").kind(EcsOnStart).run([&](auto&) { ++worldStarts; });
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto mesh = session.LoadMesh(*scene, "mesh");
    ASSERT_TRUE(mesh);
    const auto context = input.CreateContext({}, {});
    ASSERT_TRUE(context);
    ASSERT_TRUE(input.SetFocus(*context));
    ASSERT_EQ(AdvanceInputSimulation(**world, 0.01, input, *context), true);
    const auto progress = ecs_get_world_info(native.c_ptr())->frame_count_total;
    ASSERT_GT(progress, 0);
    ASSERT_TRUE(surface.Sync(Pixels(), 1));
    EXPECT_FALSE(surface.Sync(Pixels(), 2));
    const auto previous = surface.Attached();
    ASSERT_TRUE(surface.Retire(1));
    EXPECT_EQ(surface.Attached(), previous);
    ASSERT_TRUE(surface.Sync(Pixels(), 2));
    EXPECT_GT(surface.Attached(), previous);
    auto minimized = Pixels();
    minimized.Size = {};
    ASSERT_TRUE(surface.Sync(minimized, 2));
    EXPECT_FALSE(surface.Attached().IsValid());
    ASSERT_TRUE(surface.Sync(Pixels(), 2));
    backend->Controls().NextAcquire = renderer::detail::AcquireResult::kReattach;
    const auto frame = session.Present({});
    ASSERT_EQ(frame, renderer::FrameResult::kReattach);
    surface.OnFrame(*frame);
    EXPECT_FALSE(surface.Attached().IsValid());
    ASSERT_TRUE(surface.Sync(Pixels(), 2));
    const auto beforeReopen = surface.Attached();
    busy = true;
    const auto deferred = surface.Reopen(desc);
    ASSERT_FALSE(deferred);
    EXPECT_EQ(renderer::GetRendererCause(deferred.error()), RendererError::kBusy);
    EXPECT_EQ(surface.Attached(), beforeReopen);
    EXPECT_EQ(backend->Observations().DeviceOpens, 1U);
    ASSERT_TRUE(surface.Reopen(desc));
    EXPECT_FALSE(surface.Attached().IsValid());
    ASSERT_TRUE(surface.Sync(Pixels(), 2));
    EXPECT_EQ(ecs_get_world_info(native.c_ptr())->frame_count_total, progress);
    ASSERT_EQ(AdvanceInputSimulation(**world, 0.01, input, *context), true);
    EXPECT_EQ(ecs_get_world_info(native.c_ptr())->frame_count_total, progress + 1);
    EXPECT_EQ(worldStarts, 1U);
    EXPECT_EQ(backend->Observations().MeshLoads, 2U);
    ASSERT_TRUE(session.Release(*scene, *mesh));
    const auto active = surface.Attached();
    busy = true;
    unsigned destroyCalls{};
    const auto destroy = [&] -> Status
    {
        EXPECT_FALSE(surface.Attached().IsValid());
        EXPECT_EQ(backend->Observations().Events.back().Call, BackendCall::kRetireSurface);
        ++destroyCalls;
        return {};
    };
    const auto close = surface.TryClose(true, destroy);
    ASSERT_FALSE(close);
    EXPECT_EQ(renderer::GetRendererCause(close.error()), RendererError::kBusy);
    const bool windowDestroyedWhileBusy = destroyCalls != 0;
    EXPECT_FALSE(windowDestroyedWhileBusy);
    EXPECT_EQ(surface.Attached(), active);
    ASSERT_TRUE(surface.TryClose(true, destroy));
    EXPECT_EQ(destroyCalls, 1U);
    ASSERT_TRUE(session.Close());
}

TEST(DesktopSurface, FailedDeviceOpenAfterRetirement)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    DesktopSurface surface(session);
    ASSERT_TRUE(surface.Sync(Pixels(), 1));
    backend->FailNext(RendererStage::kOpen, RendererError::kNoDevice, kFault);
    const auto failed = surface.Reopen({});
    ASSERT_FALSE(failed);
    EXPECT_EQ(renderer::GetRendererCause(failed.error()), RendererError::kNoDevice);
    EXPECT_FALSE(surface.Attached().IsValid());
    EXPECT_FALSE(session.Close());
}

TEST(DesktopSurface, RejectedClose)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    DesktopSurface surface(session);
    ASSERT_TRUE(surface.Sync(Pixels(), 1));
    bool windowAlive = true;
    const auto destroy = [&] -> Status
    {
        EXPECT_FALSE(surface.Attached().IsValid());
        EXPECT_EQ(backend->Observations().Events.back().Call, BackendCall::kRetireSurface);
        windowAlive = false;
        return {};
    };
    ASSERT_TRUE(surface.TryClose(false, destroy));
    EXPECT_TRUE(windowAlive);
    ASSERT_TRUE(surface.Sync(Pixels(), 1));
    EXPECT_EQ(std::ranges::count(backend->Observations().Events, BackendCall::kAttach, &BackendEvent::Call), 1);
    ASSERT_TRUE(surface.TryClose(true, destroy));
    EXPECT_FALSE(windowAlive);
    ASSERT_TRUE(session.Close());
    const window::Window unopened;
    EXPECT_FALSE(BorrowDrawable(unopened));
}

TEST(DesktopSurface, ConfirmBeforeResize)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    ASSERT_TRUE(session.Open());
    RequestQueue queue;
    const auto endpoint = queue.Begin(false);
    DesktopSurface surface(session);
    surface.BindRequests(&queue);
    ASSERT_TRUE(surface.Sync(Pixels(), 15));
    const auto first = surface.Attached();
    int layer{};
    auto actual = Pixels(&layer);
    ASSERT_TRUE(surface.Sync(actual, 15));
    const auto second = surface.Attached();
    EXPECT_GT(second, first);
    const auto mode = endpoint.Submit(SetDisplayMode{.Borderless = true});
    ASSERT_TRUE(mode);
    const auto ready = queue.TakeReady();
    ASSERT_EQ(ready.size(), 1U);
    ASSERT_TRUE(queue.CanExecute(ready.front()));
    queue.Finish(mode->Id(), RequestState::kSucceeded, {});
    actual.Size.Width = 1024;
    ASSERT_TRUE(surface.Sync(actual, 15));
    EXPECT_GT(surface.Attached(), second);
    EXPECT_EQ(mode->State(), RequestState::kSucceeded);
    ASSERT_TRUE(surface.Retire());
    ASSERT_TRUE(session.Close());
}
} // namespace
} // namespace pg::app::detail
