#include "DesktopEvents.h"
#include "DesktopInput.h"
#include "DesktopSurface.h"
#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include "EditorRouter.h"
#include "EditorScenePreview.h"
#include "GamepadSource.h"
#include "PlayInput.h"
#include "SceneEditor.h"
#include "Win32Drawable.h"
#include "WindowController.h"
#include <EditorAssetIndex.h>
#include <Error.h>
#include <HostOperation.h>
#include <InputEvent.h>
#include <LogConfig.h>
#include <ModuleError.h>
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

[[nodiscard]] pg::Status RunEditorFrames(engine::EngineHost& host, window::Window& window, RendererSession& session,
                                         app::detail::DesktopEvents& events, EditorPlatform& platform,
                                         const EditorProject& project, std::optional<std::string_view> initialScene)
{
    EditorWindowDriver driver(window, platform);
    app::detail::DesktopInput desktop;
    app::detail::Win32GamepadSource pads;
    PlayInput input(host, desktop, project, [&](std::string_view name) { return ReadPlayAsset(project, name); });
    if (auto bound = input.BindDriver(driver); !bound)
    {
        return bound;
    }
    EditorRouter router(desktop, platform, input);
    auto& play = input.Play();
    window::Point pointer{};
    unsigned dockspace{};
    auto lastFrame = EditorPlay::Clock::now();
    EditorAssetIndex assets;
    EditorPanels panels;
    EditorOverlay overlay;
    SceneDocumentSession documents(host, assets, project.Directory, project.Schema, project.GameModule);
    EditorScenePreview preview;
    EditorScenePreview game;

    engine::HostOperationReport hostReport;
    panels.ShowRefreshResult(assets.RefreshProject(project.Directory, project.DeclaredAssets));
    if (initialScene)
    {
        panels.ShowOpenResult(*initialScene, documents.OpenScene(*initialScene, DirtyChoice::kAsk));
    }

    std::optional<app::detail::DesktopSurface> surface(std::in_place, session);
    module::ScopeHandle previewScope;
    module::ScopeHandle gameScope;
    std::uint64_t syncedRevision{};
    std::uint64_t syncedDevice{};
    bool graphicsUnavailable{};
    bool restartRenderer{};
    const auto retryGraphics = [&](const Error& error)
    {
        if (!graphicsUnavailable)
        {
            if (const auto focus = desktop.Focus(desktop.EditorContext()); !focus)
            {
                play.RequestStop();
            }
        }
        graphicsUnavailable = true;
        restartRenderer = true;
        play.ResetClock();
        const auto title =
            std::format("{} - recovering graphics ({:x}/{})", kWindowTitle, error.Domain().Value(), error.Code());
        [[maybe_unused]] const auto renamed = window.Apply(0, title);
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    };
    const auto stop = [&] -> pg::Status
    {
        if (const auto detached = game.Detach(session); !detached)
        {
            return detached;
        }
        return input.FinishStop(*documents.Play(), hostReport);
    };

    const auto run = [&] -> pg::Status
    {
        while (true)
        {
            if (auto pumped = window.Pump(); !pumped)
            {
                return pumped;
            }
            if (auto polled = events.PollGamepads(pads); !polled)
            {
                return polled;
            }
            for (const auto& event : events.Drain())
            {
                if (const auto* sample = std::get_if<input::Event>(&event))
                {
                    if (const auto* position = std::get_if<input::MousePositionEvent>(&sample->Payload))
                    {
                        pointer = {.X = position->Position.X, .Y = position->Position.Y};
                    }
                }
                const auto hit = dockspace != 0 && !graphicsUnavailable ? HitTest(dockspace, pointer) : UiHit::kEditor;
                if (auto status = router.Dispatch(event, hit); !status)
                {
                    return status;
                }
                if (const auto* message = std::get_if<window::WindowEvent>(&event);
                    message && (message->Kind == window::EventKind::kCloseRequested ||
                                message->Kind == window::EventKind::kSurfaceInvalidated))
                {
                    play.RequestClose(documents);
                }
            }
            if (const auto processed = play.ProcessRequests(); !processed)
            {
                panels.ShowPlayDiagnostic(
                    PlayError("Could not process play requests for", documents.Key(), processed.error()));
            }
            if (play.ConfirmingClose() && (graphicsUnavailable || window.Current().Minimized))
            {
                const auto answer = window.ConfirmUnsaved("Graphics unavailable. Save changes before closing?");
                auto choice = DirtyChoice::kCancel;
                if (answer == window::DialogChoice::kSave)
                {
                    choice = DirtyChoice::kSave;
                }
                else if (answer == window::DialogChoice::kDiscard)
                {
                    choice = DirtyChoice::kDiscard;
                }
                const auto resolved = play.ResolveClose(documents, choice);
                panels.ShowSaveResult(documents.Key(), resolved);
                if (!resolved)
                {
                    [[maybe_unused]] const auto shown = window.ShowError("Saving failed. Your edits are still open.");
                }
                if (!play.Closing())
                {
                    static_cast<void>(panels.TakeCloseChoice());
                    if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                    {
                        ImGui::ClosePopupToLevel(0, true);
                    }
                }
            }
            if (play.Closing())
            {
                break;
            }
            if (restartRenderer)
            {
                if (const auto restarted =
                        EditorScenePreview::RestartRenderer(session, project.Renderer, preview, game);
                    !restarted)
                {
                    retryGraphics(restarted.error());
                    continue;
                }
                surface.emplace(session);
                restartRenderer = false;
                previewScope = {};
                if (play.Mode() == EditorPlay::State::kPlaying)
                {
                    [[maybe_unused]] const auto bound = game.Bind(host, session, gameScope);
                }
            }
            if (play.Mode() == EditorPlay::State::kStopping)
            {
                if (const auto stopped = stop(); !stopped && !IsBusy(stopped.error()))
                {
                    if (session.DeviceLostError())
                    {
                        retryGraphics(stopped.error());
                        continue;
                    }
                    return stopped;
                }
            }
            const auto metrics = window.Current();
            const auto target = app::detail::BorrowDrawable(window);
            if (!target)
            {
                return std::unexpected(target.error());
            }
            if (const auto sync = surface->Sync(*target, metrics.Id); !sync)
            {
                if (!IsBusy(sync.error()))
                {
                    retryGraphics(sync.error());
                }
                continue;
            }
            const auto size = target->Size;
            if (size.Width == 0 || size.Height == 0)
            {
                play.ResetClock();
                if (auto waited = window.Wait(std::chrono::milliseconds{16}); !waited)
                {
                    return waited;
                }
                continue;
            }
            auto* scene = documents.Play();
            const auto scope = scene != nullptr ? scene->PreviewReport().World : module::ScopeHandle{};
            const auto retired = [&] -> pg::Status
            {
                if (previewScope != scope)
                {
                    if (const auto detached = preview.Detach(session); !detached)
                    {
                        return detached;
                    }
                    previewScope = scope;
                    if (scope.IsValid())
                    {
                        [[maybe_unused]] const auto bound = preview.Bind(host, session, scope);
                        syncedRevision = 0;
                    }
                }
                return documents.RetirePrevious();
            }();
            if (!retired && !IsBusy(retired.error()))
            {
                if (session.DeviceLostError())
                {
                    retryGraphics(retired.error());
                    continue;
                }
                return retired;
            }
            const auto device = session.OverlayDeviceGeneration();
            std::string viewDiagnostic;
            std::optional<SceneId> drawable;
            if (scene != nullptr && play.Mode() == EditorPlay::State::kPlaying)
            {
                const auto stepped = input.Step(*scene, EditorPlay::Clock::now());
                if (!stepped)
                {
                    panels.ShowPlayDiagnostic(
                        PlayError("Could not advance play for", documents.Key(), stepped.error()));
                }

                if (play.Mode() == EditorPlay::State::kPlaying)
                {
                    [[maybe_unused]] const auto synced = game.Sync(session, scene->PlayWorld());
                    drawable = game.Drawable();
                    viewDiagnostic = game.Diagnostic();
                }
            }
            else if (scene != nullptr && play.Mode() == EditorPlay::State::kEditing)
            {
                viewDiagnostic = SceneDiagnostic(assets, scene->PreviewReport(), preview.Diagnostic());
            }

            const auto now = EditorPlay::Clock::now();
            platform.NewFrame(metrics, std::chrono::duration<float>(now - lastFrame).count());
            lastFrame = now;
            dockspace = panels.Draw(assets, &documents, viewDiagnostic, play.Mode(), play.ConfirmingClose());
            ImGui::Render();

            if (scene != nullptr && play.Mode() == EditorPlay::State::kEditing)
            {
                if (syncedRevision != scene->PreviewRevision() || syncedDevice != device)
                {
                    [[maybe_unused]] const auto synced = preview.Sync(session, scene->PreviewWorld());
                    syncedRevision = scene->PreviewRevision();
                    syncedDevice = device;
                }
                drawable = preview.Drawable();
            }

            const auto& drawData = *ImGui::GetDrawData();
            const auto draw = overlay.Prepare(drawData, size, device);
            if (!draw)
            {
                retryGraphics(session.DeviceLostError().value_or(draw.error()));
                continue;
            }
            const auto frame =
                session.PresentOverlay(drawable, ViewForScene(dockspace, drawData, size), kSceneBackground, *draw);
            if (!frame)
            {
                retryGraphics(frame.error());
                continue;
            }
            if (*frame == FrameResult::kPresentRequested)
            {
                overlay.ConfirmPresented();
                if (graphicsUnavailable)
                {
                    [[maybe_unused]] const auto renamed = window.Apply(0, std::string{kWindowTitle});
                    graphicsUnavailable = false;
                }
            }
            surface->OnFrame(*frame);
            const auto action = panels.TakePlayAction();
            const auto refresh = panels.TakeRefreshRequest();
            const auto open = panels.TakeOpenRequest();
            if (const auto choice = panels.TakeCloseChoice())
            {
                panels.ShowSaveResult(documents.Key(), play.ResolveClose(documents, *choice));
                continue;
            }
            if (play.ConfirmingClose())
            {
                continue;
            }
            if (refresh)
            {
                panels.ShowRefreshResult(assets.RefreshProject(project.Directory, project.DeclaredAssets));
            }
            if (action && scene != nullptr)
            {
                if (*action == PlayAction::kStop)
                {
                    play.RequestStop();
                }
                else if (const auto conflict = documents.CurrentIdentityConflict())
                {
                    panels.ShowPlayConflict(*conflict);
                }
                else
                {
                    scene::SceneReport report;
                    if (const auto started = router.StartPlay(*scene, report, EditorPlay::Clock::now()); started)
                    {
                        panels.ShowPlayDiagnostic({});
                        gameScope = report.World;
                        [[maybe_unused]] const auto bound = game.Bind(host, session, gameScope);
                        play.ResetClock();
                    }
                    else
                    {
                        panels.ShowPlayDiagnostic(SceneDiagnostic(
                            assets, report,
                            input.Diagnostic().empty()
                                ? PlayError("Could not start play for", documents.Key(), started.error())
                                : input.Diagnostic()));
                    }
                }
            }
            if (open)
            {
                panels.ShowOpenResult(open->Key, documents.OpenScene(open->Key, open->Choice));
            }
        }
        return {};
    }();
    play.RequestStop();
    const auto closed = [&] -> pg::Status
    {
        if (restartRenderer)
        {
            surface.reset();
            if (const auto released = EditorScenePreview::CloseRenderer(session, preview, game); !released)
            {
                return released;
            }
        }
        if (play.Mode() == EditorPlay::State::kStopping)
        {
            if (const auto stopped = stop(); !stopped)
            {
                return stopped;
            }
        }
        if (const auto detached = preview.Detach(session); !detached)
        {
            return detached;
        }
        return documents.Close();
    };
    const auto deadline = std::chrono::steady_clock::now() + log::LogConfig{}.DefaultWait;
    auto retired = closed();
    while (!retired && IsBusy(retired.error()) && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
        retired = closed();
    }
    // Close 会同样释放附件，这里先显式退休活跃交换链。
    const auto detached = surface ? surface->Retire() : pg::Status{};
    if (!run)
    {
        return run;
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
    if (const auto opened = session.Open(project.Renderer); !opened)
    {
        return opened;
    }

    const auto frames = RunEditorFrames(host, window, session, events, platform, project, initialScene);
    const auto closed = session.Close();
    return frames ? closed : frames;
}
} // namespace pg::editor
