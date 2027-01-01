#include "EditorRuntime.h"
#ifdef PG_EDITOR_ASSET_OBSERVATION
#include <EditorAssetObservation.h>
#include <cstdio>
#include <print>
#endif
#include "DesktopDrawable.h"
#include "DesktopEvents.h"
#include "DesktopInput.h"
#include "DesktopSurface.h"
#include "EditorAssetAccess.h"
#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include "EditorRouter.h"
#include "EditorScenePreview.h"
#include "GamepadSource.h"
#include "PlayInput.h"
#include "PreviewWorker.h"
#include "RendererShutdown.h"
#include "SceneEditor.h"
#include "SceneEditorModule.h"
#include "WindowController.h"
#include <AssetIdentity.h>
#include <AssetUpdate.h>
#include <AuthorScene.h>
#include <EditorAssetIndex.h>
#include <Error.h>
#include <HostOperation.h>
#include <HostServiceAccess.h>
#include <InputEvent.h>
#include <LogConfig.h>
#include <ModuleError.h>
#include <PanguPlatform.h>
#include <PreviewBuildQueue.h>
#if PG_PLATFORM_LINUX
#include "LinuxGamepad.h" // IWYU pragma: keep
#elif PG_PLATFORM_MACOS
#include "MacGamepad.h" // IWYU pragma: keep
#endif
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <ScopeIdentity.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{

using namespace renderer;

class EditorWindowDriver final : public app::detail::NativeWindowDriver
{
public:
    EditorWindowDriver(window::Window& window, const EditorPlatform& platform)
        : NativeWindowDriver(window)
        , Platform(platform)
    {
    }
    [[nodiscard]] bool HostOwnsCapture() const noexcept override { return Platform.AnyButtonDown(); }

private:
    const EditorPlatform& Platform;
};

constexpr auto kWindowTitle = "Pangu Scene Editor";
constexpr LinearColor kSceneBackground{.R = 0.014F, .G = 0.018F, .B = 0.024F, .A = 1.0F};

[[nodiscard]] RenderView ViewForScene(unsigned dockspace, const ImDrawData& draw, PixelSize framebuffer)
{
    const auto* center = ImGui::DockBuilderGetCentralNode(dockspace);
    if (center == nullptr)
    {
        return {};
    }
    const auto rectangle = center->Rect();
    if (const auto scene = EditorScenePreview::Viewport(rectangle.ToVec4(), draw, framebuffer))
    {
        return scene->View;
    }
    return {};
}

[[nodiscard]] std::string SceneDiagnostic(const EditorAssetIndex& assets, const scene::SceneReport& report,
                                          std::string diagnostic = {})
{
    const auto pathOf = [&](scene::AssetId id) -> std::string_view
    {
        const auto entries = assets.Entries();
        const auto found = std::ranges::find(entries, id, &AssetEntry::Id);
        return found == entries.end() ? std::string_view{} : std::string_view{found->Key};
    };
    for (const auto& issue : report.Issues)
    {
        if (!diagnostic.empty())
        {
            diagnostic += '\n';
        }
        diagnostic += scene::FormatContentIssue(issue, pathOf(issue.Document), pathOf(issue.SourceAsset));
    }
    return diagnostic;
}

[[nodiscard]] std::string PlayError(std::string_view operation, std::string_view key, Error error)
{
    return std::format("{} {} ({:x}/{})", operation, key, error.Domain().Value(), error.Code());
}

[[nodiscard]] bool IsBusy(Error error) noexcept
{
    return error == module::MakeModuleError(module::ModuleError::kBusy) ||
           (error.Domain() == kRendererErrorDomain && GetRendererCause(error) == RendererError::kBusy);
}

} // namespace

struct EditorRuntime::State
{
    engine::EngineHost& Host;
    window::Window& Window;
    RendererSession& Session;
    app::detail::DesktopEvents& Events;
    EditorPlatform& Platform;
    const EditorProject& Project;
    const EditorRenderDevice& RenderDevice;
    EditorWindowDriver Driver{Window, Platform};
    app::detail::DesktopInput Desktop;
    app::detail::PlatformGamepadSource Pads;
    PlayInput Input{Host, Desktop, Project};
    EditorRouter Router{Desktop, Platform, Input};
    EditorPlay& Play{Input.Play()};
    window::Point Pointer{};
    unsigned Dockspace{};
    EditorPlay::Clock::time_point LastFrame{EditorPlay::Clock::now()};
    EditorAssetIndex Assets;
    SceneWorkspace EmptyWorkspace{Project.Schema};
    EditorPanels Panels;
    EditorOverlay Overlay;
    SceneDocumentSession Documents{Host, Assets, Project.Directory, Project.Schema, Project.GameModule};
    std::optional<PreviewMonitor> Builds;
    PreviewDelivery Delivery;
    std::string StageDiagnostic;
    bool HasStage{};
    bool Rebind{};
    std::optional<std::uint64_t> RootsRevision;
    std::vector<asset_tools::ProductId> Roots;
    EditorScenePreview Preview;
    EditorScenePreview Game;
    engine::HostOperationReport HostReport;
    std::optional<app::detail::DesktopSurface> Surface;
    module::ScopeHandle PreviewScope;
    module::ScopeHandle GameScope;
    std::uint64_t SyncedRevision{};
    std::uint64_t SyncedDevice{};
    bool GraphicsUnavailable{};
    bool RestartRenderer{};
#ifdef PG_EDITOR_ASSET_OBSERVATION
    observation::Probe Probe{Project.Directory};
    std::string Diagnostic;
#endif

    State(engine::EngineHost& host, window::Window& window, RendererSession& session,
          app::detail::DesktopEvents& events, EditorPlatform& platform, const EditorProject& project,
          const EditorRenderDevice& renderDevice)
        : Host(host)
        , Window(window)
        , Session(session)
        , Events(events)
        , Platform(platform)
        , Project(project)
        , RenderDevice(renderDevice)
    {
        Panels.BindAssets(Project.AssetAccess);
    }

    void PumpBuilds()
    {
        if (!Builds)
        {
            if ((Assets.Author() == nullptr) && !Assets.Disk().Stale)
            {
                return;
            }
            auto pin = engine::detail::HostResourceAccess::TryPin(Host, kSceneEditorModuleId);
            if (!pin)
            {
                return;
            }
            Builds.emplace(Project.Directory, Project.AuthorPolicy.value_or("AssetStage.json"), Project.Tools,
                           task::TaskProtection{{}, std::move(*pin)});
        }
        const auto* scene = Documents.Play();
        const auto revision = (scene != nullptr) ? scene->PreviewRevision() : EmptyWorkspace.Revision();
        if (RootsRevision != revision)
        {
            Roots = PreviewRoots(Documents.AuthoringScene());
            RootsRevision = revision;
        }
        const auto epoch = Assets.Epoch();
        auto result = Builds->Pump(Assets, revision, Roots, Documents.IsDirty());
#ifdef PG_EDITOR_ASSET_OBSERVATION
        if (result)
        {
            Probe.Published(*result);
        }
        if (Probe.CloseWhileBuilding && PreviewMonitorTestAccess::Building(*Builds))
        {
            std::println("editor close while building");
            Play.RequestClose(Documents);
        }
#endif
        if (auto* access = Project.AssetAccess; access != nullptr)
        {
            const auto device = Session.OverlayDeviceGeneration();
            const auto delivery = Delivery.Pump(
                *access, std::move(result), device,
                [this, device](const PreviewResult& candidate)
                {
                    const auto* active = Documents.Play();
                    const auto current = active != nullptr ? active->PreviewRevision() : EmptyWorkspace.Revision();
                    return Builds && candidate.Stamp.Revision == current && !RestartRenderer &&
                           !Session.DeviceLostError() && Session.OverlayDeviceGeneration() == device &&
                           Builds->ValidateDelivery(Assets, candidate);
                },
                &Assets);
            if (delivery)
            {
                const auto& report = *delivery;
                if (!report)
                {
                    StageDiagnostic = std::format("Preview package rejected (code={})", report.error().Code());
                }
                else
                {
                    Rebind = !HasStage;
                    HasStage = true;
                    SyncedRevision = 0;
                    const auto rejected =
                        std::ranges::count(report->Groups, false, &asset::UpdateGroupReport::Accepted);
                    StageDiagnostic = rejected != 0
                                          ? std::format("Preview kept previous assets for {} groups", rejected)
                                          : std::string{};
                }
            }
        }
        if (Assets.Epoch() != epoch && !Assets.Disk().Stale)
        {
            Panels.ShowRefreshResult();
        }
    }

    [[nodiscard]] pg::Status Stop()
    {
        if (const auto detached = Game.Detach(Session); !detached)
        {
            return detached;
        }
        const auto stopped = Input.FinishStop(*Documents.Play(), HostReport);
        if (stopped)
        {
            Delivery.ConsumerExited();
        }
        return stopped;
    }
};

RendererSession& EditorRuntime::Session() { return Data.Session; }

app::detail::DesktopSurface& EditorRuntime::Surface()
{
    return Data.Surface ? *Data.Surface : Data.Surface.emplace(Session());
}

void EditorRuntime::RequestRestart()
{
    if (!Data.GraphicsUnavailable)
    {
        if (const auto focus = Data.Desktop.Focus(Data.Desktop.EditorContext()); !focus)
        {
            Data.Play.RequestStop();
        }
    }
    Data.GraphicsUnavailable = true;
    Data.RestartRenderer = true;
    Data.Play.ResetClock();
}

void EditorRuntime::RetryGraphics(const Error& error)
{
    RequestRestart();
    const auto title =
        std::format("{} - recovering graphics ({:x}/{})", kWindowTitle, error.Domain().Value(), error.Code());
    [[maybe_unused]] const auto renamed = Data.Window.Apply(0, title);
    std::this_thread::sleep_for(std::chrono::milliseconds{100});
}

Result<std::optional<EditorFrame>> EditorRuntime::NextFrame()
{
    while (true)
    {
#if PG_PLATFORM_MACOS
        // 无可提交帧时本函数仍会反复泵送 AppKit，及时释放每轮的临时对象。
        @autoreleasepool
        {
#endif
            if (auto pumped = Data.Window.Pump(); !pumped)
            {
                return std::unexpected(pumped.error());
            }
            if (auto polled = Data.Events.PollGamepads(Data.Pads); !polled)
            {
                return std::unexpected(polled.error());
            }
            for (const auto& event : Data.Events.Drain())
            {
                if (const auto* sample = std::get_if<input::Event>(&event))
                {
                    if (const auto* position = std::get_if<input::MousePositionEvent>(&sample->Payload))
                    {
                        Data.Pointer = {.X = position->Position.X, .Y = position->Position.Y};
                    }
                }
                const auto hit = Data.Dockspace != 0 && !Data.GraphicsUnavailable
                                     ? HitTest(Data.Dockspace, Data.Pointer)
                                     : UiHit::kEditor;
                const auto generation = Data.Desktop.SurfaceId();
                if (auto status = Data.Router.Dispatch(event, hit); !status)
                {
                    return std::unexpected(status.error());
                }
                if (const auto* message = std::get_if<window::WindowEvent>(&event);
                    message != nullptr && (message->NativeGeneration == 0 || message->NativeGeneration == generation) &&
                    (message->Kind == window::EventKind::kCloseRequested ||
                     message->Kind == window::EventKind::kSurfaceInvalidated))
                {
                    Data.Play.RequestClose(Data.Documents);
                }
            }
            if (const auto processed = Data.Play.ProcessRequests(); !processed)
            {
                Data.Panels.ShowPlayDiagnostic(
                    PlayError("Could not process play requests for", Data.Documents.Key(), processed.error()));
            }
            if (Data.Play.ConfirmingClose() &&
                (Data.Play.NeedsNativeClose() || Data.GraphicsUnavailable || Data.Window.Current().Minimized))
            {
                const auto answer = Data.Window.ConfirmUnsaved("Graphics unavailable. Save changes before closing?");
                const auto resolved = Data.Play.ResolveNativeClose(Data.Documents, answer);
                Data.Panels.ShowSaveResult(Data.Documents.Key(), resolved);
                if (!answer)
                {
                    Data.Panels.ShowPlayDiagnostic(
                        PlayError("Could not confirm closing", Data.Documents.Key(), answer.error()));
                }
                if (!resolved)
                {
                    if (const auto shown = Data.Window.ShowError("Saving failed. Your edits are still open."); !shown)
                    {
                        Data.Panels.ShowPlayDiagnostic(
                            PlayError("Could not open the error dialog for", Data.Documents.Key(), shown.error()));
                    }
                }
                if (!Data.Play.Closing())
                {
                    static_cast<void>(Data.Panels.TakeCloseChoice());
                    if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                    {
                        ImGui::ClosePopupToLevel(0, true);
                    }
                }
            }
            if (Data.Play.Closing())
            {
                return std::nullopt;
            }
            if (Data.RestartRenderer)
            {
                if (const auto restarted = Data.RenderDevice.Restart(Data.Session, Data.Preview, Data.Game); !restarted)
                {
                    RetryGraphics(restarted.error());
                    continue;
                }
                Data.Surface.reset();
                Data.RestartRenderer = false;
                Data.PreviewScope = {};
                Data.Delivery.ConsumerExited();
                if (Data.Play.Mode() == EditorPlay::State::kPlaying)
                {
                    [[maybe_unused]] const auto bound = Data.Game.Bind(Data.Host, Data.Session, Data.GameScope);
                }
            }
            if (Data.Play.Mode() == EditorPlay::State::kStopping)
            {
                if (const auto stopped = Data.Stop(); !stopped && !IsBusy(stopped.error()))
                {
                    if (Data.Session.DeviceLostError())
                    {
                        RetryGraphics(stopped.error());
                        continue;
                    }
                    return std::unexpected(stopped.error());
                }
            }
            const auto metrics = Data.Window.Current();
            const auto target = app::detail::BorrowDrawable(Data.Window);
            if (!target)
            {
                return std::unexpected(target.error());
            }
            if (const auto sync = Surface().Sync(*target, metrics.Id); !sync)
            {
                if (!IsBusy(sync.error()))
                {
                    RetryGraphics(sync.error());
                }
                continue;
            }
            const auto size = target->Size;
            const bool paused = size.Width == 0 || size.Height == 0;
            if (paused || target->Surface.WaitingForFrame())
            {
                // 离开全部输出后可能在收到 suspended 之前就恢复。仅丢弃这段等帧时间。
                if (paused || target->OutsideOutputs)
                {
                    Data.Play.ResetClock();
                    Data.LastFrame = EditorPlay::Clock::now();
                }
                if (auto waited = Data.Window.Wait(std::chrono::milliseconds{16}); !waited)
                {
                    return std::unexpected(waited.error());
                }
                continue;
            }
            Data.PumpBuilds();
            auto* scene = Data.Documents.Play();
            const auto scope = scene != nullptr ? scene->PreviewReport().World : module::ScopeHandle{};
            const auto retired = [&] -> pg::Status
            {
                if (Data.Rebind && Data.Play.Mode() == EditorPlay::State::kPlaying)
                {
                    if (const auto detached = Data.Game.Detach(Data.Session); !detached)
                    {
                        return detached;
                    }
                    [[maybe_unused]] const auto bound = Data.Game.Bind(Data.Host, Data.Session, Data.GameScope);
                }
                if (Data.PreviewScope != scope || Data.Rebind)
                {
                    if (const auto detached = Data.Preview.Detach(Data.Session); !detached)
                    {
                        return detached;
                    }
                    Data.PreviewScope = scope;
                    Data.Rebind = false;
                    if (scope.IsValid())
                    {
                        [[maybe_unused]] const auto bound = Data.Preview.Bind(Data.Host, Data.Session, scope);
                        Data.SyncedRevision = 0;
                    }
                }
                return Data.Documents.RetirePrevious();
            }();
            if (!retired && !IsBusy(retired.error()))
            {
                if (Data.Session.DeviceLostError())
                {
                    RetryGraphics(retired.error());
                    continue;
                }
                return std::unexpected(retired.error());
            }
            const auto device = Data.Session.OverlayDeviceGeneration();
            std::string viewDiagnostic;
            std::optional<SceneId> drawable;
            if (scene != nullptr && Data.Play.Mode() == EditorPlay::State::kPlaying && Data.Input.Starting())
            {
                // 冷产品可能在首次绑定时才报告失败。严格启动不能把 GPU 替代项算作就绪。
                const auto synced = Data.Game.Sync(Data.Session, scene->PlayWorld(), false);
                Data.Play.ResetClock();
                if (synced && Data.Input.ConfirmStartup(*scene, Data.Game.ProductsReady(), Data.Game.Substitutions()))
                {
                    drawable = Data.Game.Drawable();
                    viewDiagnostic = Data.Game.Diagnostic();
                }
                else if (synced || (!IsBusy(synced.error()) && !Data.Session.DeviceLostError()))
                {
                    Data.Panels.ShowPlayDiagnostic("Could not start Play. " + Data.Input.Diagnostic() + "\n" +
                                                   Data.Game.Diagnostic());
                    Data.Play.RequestStop();
                }
            }
            else if (scene != nullptr && Data.Play.Mode() == EditorPlay::State::kPlaying)
            {
                const auto stepped = Data.Input.Step(*scene, EditorPlay::Clock::now());
                if (!stepped)
                {
                    Data.Panels.ShowPlayDiagnostic(
                        PlayError("Could not advance play for", Data.Documents.Key(), stepped.error()));
                }

                if (Data.Play.Mode() == EditorPlay::State::kPlaying)
                {
                    [[maybe_unused]] const auto synced = Data.Game.Sync(Data.Session, scene->PlayWorld(), false);
                    drawable = Data.Game.Drawable();
                    viewDiagnostic = Data.Game.Diagnostic();
                }
            }
            else if (scene != nullptr && Data.Play.Mode() == EditorPlay::State::kEditing)
            {
                viewDiagnostic = SceneDiagnostic(Data.Assets, scene->PreviewReport(), Data.Preview.Diagnostic());
            }
            if (Data.Builds && !Data.Builds->Diagnostic().empty())
            {
                if (!viewDiagnostic.empty())
                {
                    viewDiagnostic += '\n';
                }
                viewDiagnostic += Data.Builds->Diagnostic();
            }
            if (!Data.StageDiagnostic.empty())
            {
                if (!viewDiagnostic.empty())
                {
                    viewDiagnostic += '\n';
                }
                viewDiagnostic += Data.StageDiagnostic;
            }
#if PG_PLATFORM_MACOS
            if (const auto& platformDiagnostic = Data.Platform.Diagnostic(); !platformDiagnostic.empty())
            {
                if (!viewDiagnostic.empty())
                {
                    viewDiagnostic += '\n';
                }
                viewDiagnostic += platformDiagnostic;
            }
#endif

            const auto now = EditorPlay::Clock::now();
#ifdef PG_EDITOR_ASSET_OBSERVATION
            Data.Probe.Input();
            if (!Data.Probe.Control.empty() &&
                (scene == nullptr || !Data.Probe.Replay(*scene, Data.Input, Data.Desktop)))
            {
                std::println(stderr, "Editor fixed-step observation failed");
                Data.Play.RequestClose(Data.Documents);
            }
            Data.Diagnostic = viewDiagnostic;
#endif
            Data.Platform.NewFrame(metrics, std::chrono::duration<float>(now - Data.LastFrame).count());
            Data.LastFrame = now;
            Data.Dockspace = Data.Panels.Draw(Data.Assets, &Data.Documents, viewDiagnostic, Data.Play.Mode(),
                                              Data.Play.ConfirmingClose(), &Data.EmptyWorkspace);
#ifdef PG_EDITOR_ASSET_OBSERVATION
            Data.Probe.MarkFrame();
#endif
            ImGui::Render();

            if (scene != nullptr &&
                (Data.Play.Mode() == EditorPlay::State::kEditing || Data.Play.Mode() == EditorPlay::State::kPlaying))
            {
                if (Data.SyncedRevision != scene->PreviewRevision() || Data.SyncedDevice != device)
                {
                    const auto synced = Data.Preview.Sync(Data.Session, scene->PreviewWorld());
                    // 首次同步可能仍在等待共享读取或设备上传，下一帧继续推进。
                    if (synced || !IsBusy(synced.error()))
                    {
                        Data.SyncedRevision = scene->PreviewRevision();
                        Data.SyncedDevice = device;
                    }
                }
                if (Data.Play.Mode() == EditorPlay::State::kEditing)
                {
                    drawable = Data.Preview.Drawable();
                }
            }

            const auto& drawData = *ImGui::GetDrawData();
            const auto draw = Data.Overlay.Prepare(drawData, size, device);
            if (!draw)
            {
                RetryGraphics(Data.Session.DeviceLostError().value_or(draw.error()));
                continue;
            }

            return EditorFrame{
                .World = Data.Play.Mode() == EditorPlay::State::kPlaying ? Data.GameScope : Data.PreviewScope,
                .Drawable = drawable,
                .View = ViewForScene(Data.Dockspace, drawData, size),
                .Draw = *draw,
            };
#if PG_PLATFORM_MACOS
        }
#endif
    }
}

std::optional<FrameResult> EditorRuntime::Present(const EditorFrame& prepared)
{
#ifdef PG_EDITOR_ASSET_OBSERVATION
    auto primary = prepared.Drawable;
    std::optional<SceneId> right;
    if (Data.Play.Mode() == EditorPlay::State::kPlaying && primary && Data.Preview.Drawable())
    {
        right = primary;
        primary = Data.Preview.Drawable();
    }
    const auto frame = Session().PresentOverlay(primary, prepared.View, kSceneBackground, prepared.Draw, right);
#else
    const auto frame = Session().PresentOverlay(prepared.Drawable, prepared.View, kSceneBackground, prepared.Draw);
#endif
    if (!frame)
    {
        RetryGraphics(frame.error());
        return std::nullopt;
    }
    if (*frame == FrameResult::kPresentRequested)
    {
        Data.Overlay.ConfirmPresented();
#ifdef PG_EDITOR_ASSET_OBSERVATION
        const auto playing = right ? Data.GameScope : module::ScopeHandle{};
        Data.Probe.Presented(*Data.Project.AssetAccess, Data.PreviewScope, playing, prepared.View,
                             Session().OverlayDeviceGeneration(),
                             Data.Preview.ProductsReady() && (!right || Data.Game.ProductsReady()),
                             Data.Documents.IsDirty(), Data.Diagnostic, Data.Documents.Key());
        if (std::exchange(Data.Probe.Reopen, false))
        {
            RequestRestart();
        }
        if (Data.Probe.Closing)
        {
            Data.Play.RequestClose(Data.Documents);
        }
#endif
        if (Data.GraphicsUnavailable)
        {
            [[maybe_unused]] const auto renamed = Data.Window.Apply(0, std::string{kWindowTitle});
            Data.GraphicsUnavailable = false;
        }
    }
    Surface().OnFrame(*frame);

    ApplyActions(*frame);
    return *frame;
}

void EditorRuntime::ApplyActions(FrameResult frame)
{
    auto* scene = Data.Documents.Play();
    const auto action = Data.Panels.TakePlayAction();
    const auto inspection = Data.Panels.TakeInspectorAction();
    const auto refresh = Data.Panels.TakeRefreshRequest();
    const auto open = Data.Panels.TakeOpenRequest();
    const auto closeChoice = Data.Panels.TakeCloseChoice();
    if (Data.Play.ConfirmingClose())
    {
        if (const auto resolved = Data.Play.ResolveOverlayClose(Data.Documents, frame, closeChoice))
        {
            Data.Panels.ShowSaveResult(Data.Documents.Key(), *resolved);
        }
        return;
    }
    if (refresh)
    {
        RefreshEditorAssets(Data.Project, Data.Assets, Data.Panels);
    }
    if (inspection.Retry && Data.Project.AssetAccess != nullptr)
    {
        if (inspection.Failure)
        {
            const auto retried = Data.Project.AssetAccess->Retry(*inspection.Failure);
            Data.StageDiagnostic = retried ? std::string{} : "Unable to retry this read. Check the source and rebuild.";
        }
        else if (Data.Builds)
        {
            Data.Delivery.ConsumerExited();
            Data.Builds->Wake();
        }
        Data.SyncedRevision = 0;
    }
    if (Data.Play.Mode() == EditorPlay::State::kEditing && Data.Assets.Author() != nullptr)
    {
        auto* workspace = Data.Documents.Workspace();
        Data.Panels.Browser().Pump(Data.Assets, workspace != nullptr ? *workspace : Data.EmptyWorkspace);
    }
    if (action && scene != nullptr)
    {
        if (*action == PlayAction::kStop)
        {
            Data.Play.RequestStop();
        }
        else if (const auto conflict = Data.Documents.CurrentIdentityConflict())
        {
            Data.Panels.ShowPlayConflict(*conflict);
        }
        else
        {
            scene::SceneReport report;
            if (*action == PlayAction::kAllowFallback)
            {
                Data.Input.AllowFallbackOnce();
            }
            if (const auto started = Data.Router.StartPlay(*scene, report, EditorPlay::Clock::now()); started)
            {
                Data.Panels.ShowPlayDiagnostic(Data.Input.Diagnostic());
                Data.GameScope = report.World;
                if (const auto bound = Data.Game.Bind(Data.Host, Data.Session, Data.GameScope); !bound)
                {
                    Data.Panels.ShowPlayDiagnostic(
                        PlayError("Could not bind Play for", Data.Documents.Key(), bound.error()));
                    Data.Play.RequestStop();
                }
                Data.Play.ResetClock();
            }
            else
            {
                Data.Panels.ShowPlayDiagnostic(
                    SceneDiagnostic(Data.Assets, report,
                                    Data.Input.Diagnostic().empty()
                                        ? PlayError("Could not start play for", Data.Documents.Key(), started.error())
                                        : Data.Input.Diagnostic()));
            }
        }
    }
    if (open)
    {
        const auto result = Data.Documents.OpenScene(open->Key, open->Choice);
        if (result.State == EditorOpenState::kOpened && Data.Builds)
        {
            Data.Builds->NewSession();
            Data.Delivery.Reset();
            Data.StageDiagnostic.clear();
            Data.RootsRevision.reset();
        }
        Data.Panels.ShowOpenResult(open->Key, result);
    }
}

namespace
{
[[nodiscard]] pg::Status RunEditorFrames(engine::EngineHost& host, window::Window& window, RendererSession& session,
                                         app::detail::DesktopEvents& events, EditorPlatform& platform,
                                         const EditorProject& project, const EditorRenderDevice& renderDevice,
                                         std::optional<std::string_view> initialScene)
{
    EditorRuntime::State state(host, window, session, events, platform, project, renderDevice);
    if (auto bound = state.Input.BindDriver(state.Driver); !bound)
    {
        return bound;
    }
    RefreshEditorAssets(project, state.Assets, state.Panels);
    if (!state.EmptyWorkspace.BindAssetEditHost(project.Directory) && state.Assets.Author() != nullptr)
    {
        state.Panels.ShowAuthorError("Project Assets is unavailable for editing. Browsing remains available.");
    }
    if (initialScene)
    {
        state.Panels.ShowOpenResult(*initialScene, state.Documents.OpenScene(*initialScene, DirtyChoice::kAsk));
    }

    EditorRuntime runtime(state);
    const auto run = RunEditorLoop(runtime);
    const auto drained = state.Builds ? state.Builds->Close() : pg::Status{};
#ifdef PG_EDITOR_ASSET_OBSERVATION
    std::println("editor drained={}", drained.has_value());
#endif
    state.Delivery.Reset();
    state.Play.RequestStop();
    const auto closed = [&] -> pg::Status
    {
        if (state.RestartRenderer)
        {
            state.Surface.reset();
            if (const auto released = EditorScenePreview::CloseRenderer(state.Session, state.Preview, state.Game);
                !released)
            {
                return released;
            }
        }
        if (state.Play.Mode() == EditorPlay::State::kStopping)
        {
            if (const auto stopped = state.Stop(); !stopped)
            {
                return stopped;
            }
        }
        if (const auto detached = state.Preview.Detach(state.Session); !detached)
        {
            return detached;
        }
        return state.Documents.Close();
    };
    const auto deadline = std::chrono::steady_clock::now() + log::LogConfig{}.DefaultWait;
    auto retired = closed();
    while (!retired && (IsBusy(retired.error()) || IsSurfaceRetirementPending(retired.error())) &&
           std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(IsSurfaceRetirementPending(retired.error())
                                        ? app::detail::kSurfaceRetirementRetryDelay
                                        : std::chrono::milliseconds{1});
        retired = closed();
    }
    // Close 会同样释放附件，这里先显式退休活跃交换链。
    const auto detached = state.Surface ? state.Surface->Retire() : pg::Status{};
    if (!run)
    {
        return run;
    }
    if (!drained)
    {
        return drained;
    }
    return retired ? detached : retired;
}

} // namespace

pg::Status RunSceneEditor(engine::EngineHost& host, const EditorProject& project,
                          std::optional<std::string_view> initialScene)
{
    const auto access = AcquireRenderer(host);
    if (!access)
    {
        return std::unexpected(access.error());
    }
    const auto borrow = access->TryBorrow();
    if (!borrow)
    {
        return std::unexpected(borrow.error());
    }
    app::detail::DesktopEvents events;
    window::Window window;
    if (auto created = window.Open({.Title = kWindowTitle, .Content = {.Width = 1120, .Height = 720}},
                                   window::Role::kEditor, events);
        !created)
    {
        return created;
    }
    EditorPlatform platform;
    if (auto opened = platform.Open(window); !opened)
    {
        return opened;
    }
    auto& session = **borrow;
    auto rendererDesc = project.Renderer;
#if PG_PLATFORM_LINUX
    const auto presentation = app::detail::BorrowDrawable(window);
    if (!presentation)
    {
        return std::unexpected(presentation.error());
    }
    rendererDesc.PresentationSurface = &presentation->Surface;
#endif
    const EditorRenderDevice renderDevice(std::move(rendererDesc));
    if (const auto opened = renderDevice.Open(session); !opened)
    {
        return opened;
    }

    const auto frames = RunEditorFrames(host, window, session, events, platform, project, renderDevice, initialScene);
    const auto closed = app::detail::CloseRendererWithSurface(session);
    return frames ? closed : frames;
}
} // namespace pg::editor
