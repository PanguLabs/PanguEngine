#include "GraphicsApplication.h"
#include "Desktop/RendererShutdown.h"
#include "MobileInputSession.h"
#include <PanguPlatform.h>

#if PG_PLATFORM_ANDROID
#include "MobileObservation.h"
#endif
#include <string_view>

#include <ApplicationModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <GameEntry.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputContext.h>
#include <InputModule.h>
#include <InputSystem.h>
#include <LogConfig.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <PanguApplication.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <WorldRenderScene.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <optional>
#include <print>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace pg::app
{
namespace detail
{
Status GraphicsApplication::Open() noexcept { return Session.Open(OpenDesc); }
Status GraphicsApplication::Close() noexcept { return CloseRendererWithSurface(Session); }

Result<LoopControl> GraphicsApplication::Frame(GameEntry& entry, const Drawable& drawable) noexcept
{
    return Frame(entry, drawable, std::max(NativeGeneration, std::uint64_t{1}));
}

bool GraphicsApplication::IsStale(std::uint64_t generation) const noexcept
{
    return generation < NativeGeneration || (GenerationRetired && generation == NativeGeneration);
}

Status GraphicsApplication::Sync(const Drawable& drawable, std::uint64_t generation) noexcept
{
    if (IsStale(generation))
    {
        return {};
    }
    const bool forgetDrawable = generation != NativeGeneration || drawable.Size.Width == 0 || drawable.Size.Height == 0;
    NativeGeneration = generation;
    GenerationRetired = false;
    const auto synced = Surface.Sync(drawable, generation);
    if (forgetDrawable)
    {
        CurrentDrawable.reset();
    }
    return synced;
}

Result<LoopControl> GraphicsApplication::Frame(GameEntry& entry, const Drawable& drawable,
                                               std::uint64_t generation) noexcept
{
    if (IsStale(generation))
    {
        return LoopControl::kContinue;
    }
    NativeGeneration = generation;
    GenerationRetired = false;
    CurrentDrawable = drawable;
    FrameRetirementFailure.reset();
    GraphicsContext context(*this);
    const auto frame = entry.Frame(context);
    if (const auto lost = Session.DeviceLostError())
    {
        return std::unexpected(*lost);
    }
    if (frame && FrameFailure)
    {
        return std::unexpected(*FrameFailure);
    }
    if (frame == LoopControl::kContinue && FrameRetirementFailure)
    {
        return std::unexpected(*FrameRetirementFailure);
    }
    return frame;
}

Status GraphicsApplication::Reopen() noexcept
{
    const auto opened = Surface.Reopen(OpenDesc);
    if (opened)
    {
        FrameFailure.reset();
        FrameRetirementFailure.reset();
    }
    else if (renderer::IsSurfaceRetirementPending(opened.error()))
    {
        FrameRetirementFailure = opened.error();
    }
    else if (!FrameFailure && !Session.RecoveryError())
    {
        FrameFailure = opened.error();
    }
    return opened;
}

Status GraphicsApplication::RetireDrawable() noexcept
{
    CurrentDrawable.reset();
    return Surface.Retire();
}

Status GraphicsApplication::RetireDrawable(std::uint64_t generation) noexcept
{
    if (IsStale(generation))
    {
        return {};
    }
    NativeGeneration = generation;
    GenerationRetired = true;
    CurrentDrawable.reset();

    const auto deadline = std::chrono::steady_clock::now() + log::LogConfig{}.DefaultWait;
    for (;;)
    {
        const auto retired = Surface.Retire(generation);
        if (retired)
        {
            return {};
        }
        if (!renderer::IsSurfaceRetirementPending(retired.error()) || std::chrono::steady_clock::now() >= deadline)
        {
            // Glue 仍保活窗口，关闭必须在归还原生借用前完成。
            [[maybe_unused]] const auto closed = CloseRendererWithSurface(Session);
            Surface.OnFrame(FrameResult::kReattach);
            return retired;
        }
        std::this_thread::sleep_for(kSurfaceRetirementRetryDelay);
    }
}

Result<FrameResult> GraphicsApplication::Present(auto draw) noexcept
{
    if (FrameFailure)
    {
        return std::unexpected(*FrameFailure);
    }
    if (FrameRetirementFailure)
    {
        return std::unexpected(*FrameRetirementFailure);
    }
    if (const auto recovery = Session.RecoveryError())
    {
        return std::unexpected(*recovery);
    }
    if (!CurrentDrawable)
    {
        return FrameResult::kSkipped;
    }
    if (const auto ready = Sync(*CurrentDrawable, NativeGeneration); !ready)
    {
        if (renderer::IsSurfaceRetirementPending(ready.error()))
        {
            FrameRetirementFailure = ready.error();
        }
        else
        {
            FrameFailure = ready.error();
        }
        return std::unexpected(ready.error());
    }
    const auto frame = draw(Session);
    if (!frame)
    {
        const auto error = frame.error();
        if (renderer::IsSurfaceRetirementPending(error))
        {
            FrameRetirementFailure = error;
        }
        else if (error != renderer::MakeRendererError(renderer::RendererStage::kSubmit,
                                                      renderer::RendererError::kInvalidVertex) &&
                 error != renderer::MakeRendererError(renderer::RendererStage::kScene,
                                                      renderer::RendererError::kSceneSyncIncomplete))
        {
            FrameFailure = error;
        }
    }
    else
    {
#if PG_PLATFORM_ANDROID
        if (*frame == FrameResult::kPresentRequested)
        {
            if (auto* const observer = GetMobileObservation())
            {
                observer->Presented(NativeGeneration, Surface.Attached());
            }
        }
#endif
        Surface.OnFrame(*frame);
    }
    return frame;
}

Status GraphicsApplication::RunFrames(DesktopWindow& window, GameEntry& entry) noexcept
{
    auto* const mobile = window.MobileInput();
    std::optional<input::InputSystem> inputs;
    input::ContextId context{};
    if (mobile == nullptr)
    {
        inputs.emplace();
        const auto created = inputs->CreateContext({}, {});
        if (!created)
        {
            return std::unexpected(created.error());
        }
        context = *created;
    }

    using Clock = std::chrono::steady_clock;
    auto previous = Clock::now();
    for (;;)
    {
        const auto drawable = window.Poll();
        if (!drawable)
        {
            return std::unexpected(drawable.error());
        }
        if (!*drawable)
        {
            return {};
        }
        const auto generation = window.NativeGeneration();
        const auto size = (**drawable).Size;
        if (IsStale(generation) || size.Width == 0 || size.Height == 0)
        {
            if (const auto paused = Sync(**drawable, generation); !paused)
            {
                if (!renderer::IsSurfaceRetirementPending(paused.error()))
                {
                    return paused;
                }
                std::this_thread::sleep_for(kSurfaceRetirementRetryDelay);
                previous = Clock::now();
                continue;
            }
            if (const auto waited = window.WaitForEvent(); !waited)
            {
                return waited;
            }
            previous = Clock::now();
            continue;
        }

        const auto now = Clock::now();
        const bool reset = mobile != nullptr && mobile->TakeClockReset();
        if (reset)
        {
            previous = now;
        }
#if PG_PLATFORM_ANDROID
        if (auto* const observer = GetMobileObservation())
        {
            observer->Tick(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count(), reset);
        }
#endif
        const auto elapsed = std::max(now - previous, Clock::duration{1});
        previous = now;
        const auto delta = std::chrono::duration<double>(elapsed).count();
        const auto running = inputs ? entry.AdvanceInput(delta, *inputs, context, {}) : mobile->Advance(entry, delta);
        if (!running)
        {
            return std::unexpected(running.error());
        }
        if (!*running)
        {
            return {};
        }
        const auto frame = Frame(entry, **drawable, generation);
        if (!frame)
        {
            if (!renderer::IsSurfaceRetirementPending(frame.error()))
            {
                return std::unexpected(frame.error());
            }
            std::this_thread::sleep_for(kSurfaceRetirementRetryDelay);
            previous = Clock::now();
            continue;
        }
        if (*frame == LoopControl::kStop)
        {
            return {};
        }
    }
}

Status GraphicsApplication::Run(DesktopWindow& window, GameEntry& entry) noexcept
{
    if (auto* const mobile = window.MobileInput())
    {
        Surface.BindRequests(&mobile->Game().Queue());
    }
    const auto opened = Open();
    const auto frames = opened ? RunFrames(window, entry) : opened;
    if (auto* const mobile = window.MobileInput())
    {
        Surface.BindRequests(nullptr);
        window.BindMobileInput(nullptr);
        mobile->BeginStop();
    }
    const auto retired = entry.FinishWorld();
    const auto closed = Close();
    if (!frames)
    {
        return frames;
    }
    return retired ? closed : retired;
}

Status RunGraphicsSession(renderer::RendererSession& session, DesktopWindow& window, GameEntry& entry,
                          renderer::RendererOpenDesc desc) noexcept
{
    desc.Quad = entry.GetQuad();
    GraphicsApplication app(session, std::move(desc));
    window.ActiveApplication = &app;
    const auto result = app.Run(window, entry);
    window.ActiveApplication = nullptr;
    return result;
}

Status DesktopWindow::Run(renderer::RendererSession& session, GameEntry& entry,
                          renderer::RendererOpenDesc desc) noexcept
{
    return RunGraphicsSession(session, *this, entry, std::move(desc));
}

Status DesktopWindow::RetireDrawable() noexcept
{
    return ActiveApplication != nullptr ? ActiveApplication->RetireDrawable() : Status{};
}

Status DesktopWindow::RetireDrawable(std::uint64_t generation) noexcept
{
    return ActiveApplication != nullptr ? ActiveApplication->RetireDrawable(generation) : Status{};
}

Status RunGameGraphics(const engine::EngineHost& host, GraphicsApplicationPlatform& platform, GameEntry& entry,
                       renderer::RendererOpenDesc desc) noexcept
{
    const auto access = renderer::AcquireRenderer(host);
    if (!access)
    {
        return std::unexpected(access.error());
    }
    const auto borrow = access->TryBorrow();
    return borrow ? platform.Run(**borrow, entry, std::move(desc)) : Status{std::unexpected(borrow.error())};
}

Status RunGraphicsApplication(GraphicsApplicationPlatform& platform, GameEntry& entry,
                              std::span<const module::QueryModuleFn> platformQueries) noexcept
{
    std::vector<module::QueryModuleFn> queries{
        renderer::QueryRendererModule,
        input::QueryInputModule,
        QueryApplicationModule,
    };
    queries.insert(queries.end(), platformQueries.begin(), platformQueries.end());
    const engine::HostStartupConfig config{
        .AdditionalResidentQueries = queries,
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    engine::EngineHost host;
    engine::HostOperationReport report;
    const auto started = host.Start(config, report);
    const auto frames = started ? platform.RunFixture(host, entry) : started;
    const auto begun = host.BeginShutdown(report);
    const auto closed = host.TryFinishShutdown(report);
    if (!frames)
    {
        return frames;
    }
    return begun ? closed : begun;
}

int GraphicsExitCode(Status outcome) noexcept
{
    if (outcome)
    {
        return EXIT_SUCCESS;
    }
    const auto error = outcome.error();
    std::print(stderr, "Pangu Application: error domain={:x} code={}", error.Domain().Value(), error.Code());
    if (const auto native = error.Native())
    {
        std::print(stderr, " native-source={:x} native-code={}", native->Source.Value, native->Value);
    }
    std::fputc('\n', stderr);
    if (error.Domain() == renderer::kRendererErrorDomain &&
        renderer::GetRendererCause(error) == renderer::RendererError::kPresentationUnavailable)
    {
        std::fputs("Pangu Application: Windowed presentation is unavailable on this renderer\n", stderr);
    }
    return EXIT_FAILURE;
}
} // namespace detail

GraphicsContext::GraphicsContext(detail::GraphicsApplication& app) noexcept
    : App(app)
{
}

Result<FrameResult> GraphicsContext::Present(LinearColor color) noexcept
{
    return App.Present([color](auto& session) { return session.Present(color); });
}
Result<FrameResult> GraphicsContext::PresentIndexedMesh(LinearColor clearColor,
                                                        const renderer::MeshTransform& transform) noexcept
{
    return App.Present([clearColor, &transform](auto& session)
                       { return session.PresentIndexedMesh(clearColor, transform); });
}

Result<FrameResult> GraphicsContext::PresentIndexedMesh(LinearColor clearColor) noexcept
{
    return App.Present([clearColor](auto& session) { return session.PresentIndexedMesh(clearColor); });
}
Result<FrameResult> GraphicsContext::PresentTriangle(LinearColor clearColor,
                                                     const std::array<TriangleVertex, 3>& vertices) noexcept
{
    return App.Present([&](auto& session) { return session.PresentTriangle(clearColor, vertices); });
}
Result<renderer::SceneId> GraphicsContext::CreateScene() noexcept { return App.Session.CreateScene(); }

Status GraphicsContext::SyncWorldScene(WorldRenderScene& bridge, ecs::World& world) noexcept
{
    // 同步在场景级提交。随后不同视图的呈现共用同一份结果。
    return bridge.Sync(world, App.Session);
}

Status GraphicsContext::DestroyScene(renderer::SceneId scene) noexcept { return App.Session.DestroyScene(scene); }

Result<renderer::MeshId> GraphicsContext::LoadMesh(renderer::SceneId scene, std::string_view key) noexcept
{
    return App.Session.LoadMesh(scene, key);
}

Result<renderer::TextureId> GraphicsContext::LoadTexture(renderer::SceneId scene, std::string_view key) noexcept
{
    return App.Session.LoadTexture(scene, key);
}

Result<renderer::MaterialId> GraphicsContext::CreateMaterial(renderer::SceneId scene,
                                                             renderer::TextureId texture) noexcept
{
    return App.Session.CreateMaterial(scene, texture);
}

Result<renderer::InstanceId> GraphicsContext::AddInstance(renderer::SceneId scene,
                                                          const renderer::InstanceDesc& desc) noexcept
{
    return App.Session.AddInstance(scene, desc);
}

Status GraphicsContext::UpdateInstance(renderer::SceneId scene, renderer::InstanceId instance,
                                       const renderer::InstanceDesc& desc) noexcept
{
    return App.Session.UpdateInstance(scene, instance, desc);
}

Status GraphicsContext::RemoveInstance(renderer::SceneId scene, renderer::InstanceId instance) noexcept
{
    return App.Session.RemoveInstance(scene, instance);
}

Status GraphicsContext::Release(renderer::SceneId scene, renderer::MeshId mesh) noexcept
{
    return App.Session.Release(scene, mesh);
}

Status GraphicsContext::Release(renderer::SceneId scene, renderer::TextureId texture) noexcept
{
    return App.Session.Release(scene, texture);
}

Status GraphicsContext::Release(renderer::SceneId scene, renderer::MaterialId material) noexcept
{
    return App.Session.Release(scene, material);
}

Result<FrameResult> GraphicsContext::PresentScene(renderer::SceneId scene, const renderer::RenderView& view,
                                                  LinearColor clearColor) noexcept
{
    return App.Present([&](auto& session) { return session.PresentScene(scene, view, clearColor); });
}

Status GraphicsContext::ReopenGraphics() noexcept { return App.Reopen(); }

bool GraphicsContext::IsGraphicsRecoveryPaused() const noexcept { return App.Session.RecoveryError().has_value(); }
} // namespace pg::app
