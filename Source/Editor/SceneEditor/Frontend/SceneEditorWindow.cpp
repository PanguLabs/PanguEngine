#include "EditorInput.h"
#include "EditorOverlay.h"
#include "EditorPanels.h"
#include "EditorPlay.h"
#include "EditorScenePreview.h"
#include "NativeSurface.h"
#include "SceneEditor.h"
#include "Win32WindowSupport.h"
#include <EditorAssetIndex.h>
#include <Error.h>
#include <HostOperation.h>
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
#include <algorithm>
#include <basetsd.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <libloaderapi.h>
#include <minwindef.h>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <winbase.h>
#include <windef.h>
#include <winuser.h>

namespace pg::editor
{
namespace
{
using app::detail::Win32WindowError;
using namespace renderer;

constexpr auto kWindowClass = L"PanguSceneEditor";
constexpr auto kWindowTitle = L"Pangu Scene Editor";
constexpr LinearColor kSceneBackground{.R = 0.014F, .G = 0.018F, .B = 0.024F, .A = 1.0F};

[[nodiscard]] RenderView ViewForScene(unsigned dockspace)
{
    const auto* viewport = ImGui::GetMainViewport();
    const auto* center = ImGui::DockBuilderGetCentralNode(dockspace);
    if (center == nullptr || viewport->Size.x <= 0.0F || viewport->Size.y <= 0.0F)
    {
        return {};
    }
    const auto x = (center->Pos.x - viewport->Pos.x + (center->Size.x * 0.5F)) / viewport->Size.x;
    const auto y = (center->Pos.y - viewport->Pos.y + (center->Size.y * 0.5F)) / viewport->Size.y;
    const auto scaleX = center->Size.x / viewport->Size.x;
    const auto scaleY = center->Size.y / viewport->Size.y;
    return {
        .WorldToClip =
            {
                .Elements =
                    {
                        scaleX,
                        0,
                        0,
                        0,
                        0,
                        scaleY,
                        0,
                        0,
                        0,
                        0,
                        1,
                        0,
                        (2 * x) - 1,
                        1 - (2 * y),
                        0,
                        1,
                    },
            },
    };
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        // Win32 通过 LPARAM 和 GWLP_USERDATA 传递窗口私有对象地址。
        // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
    }
    if (message == WM_DPICHANGED)
    {
        app::detail::ResizeForWin32DpiChange(window, lParam);
        return 0;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr)
    auto* input = reinterpret_cast<EditorInput*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (input != nullptr)
    {
        if (message == WM_CLOSE)
        {
            // 等待作者文档决定和 Renderer 退休，期间保留 HWND。
            input->RequestClose();
            return 0;
        }
        if (const auto result = input->HandleMessage(window, message, wParam, lParam); result != 0)
        {
            return result;
        }
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

class EditorWindow
{
public:
    EditorWindow() = default;
    EditorWindow(const EditorWindow&) = delete;
    EditorWindow& operator=(const EditorWindow&) = delete;
    EditorWindow(EditorWindow&&) = delete;
    EditorWindow& operator=(EditorWindow&&) = delete;
    ~EditorWindow()
    {
        if (Handle != nullptr)
        {
            DestroyWindow(Handle);
        }
        if (Class != 0)
        {
            UnregisterClassW(kWindowClass, Instance);
        }
    }

    [[nodiscard]] pg::Status Create(EditorInput& input)
    {
        if (const auto dpi = app::detail::EnableWin32DpiAwareness(); !dpi)
        {
            return dpi;
        }
        Instance = GetModuleHandleW(nullptr);
        if (Instance == nullptr)
        {
            return Win32WindowError();
        }
        WNDCLASSW description{};
        description.lpfnWndProc = WindowProc;
        description.hInstance = Instance;
        description.hCursor = LoadCursor(nullptr, IDC_ARROW);
        description.lpszClassName = kWindowClass;
        Class = RegisterClassW(&description);
        if (Class == 0)
        {
            return Win32WindowError();
        }

        constexpr auto kStyle = WS_OVERLAPPEDWINDOW;
        constexpr int kInitialWidth = 1120;
        constexpr int kInitialHeight = 720;
        const auto dpi = GetDpiForSystem();
        RECT frame{
            .left = 0,
            .top = 0,
            .right = MulDiv(kInitialWidth, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI),
            .bottom = MulDiv(kInitialHeight, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI),
        };
        if (AdjustWindowRectExForDpi(&frame, kStyle, FALSE, 0, dpi) == FALSE)
        {
            return Win32WindowError();
        }
        Handle = CreateWindowW(kWindowClass, kWindowTitle, kStyle, CW_USEDEFAULT, CW_USEDEFAULT,
                               frame.right - frame.left, frame.bottom - frame.top, nullptr, nullptr, Instance, &input);
        return Handle != nullptr ? pg::Status{} : Win32WindowError();
    }

    [[nodiscard]] HWND Get() const noexcept { return Handle; }

    [[nodiscard]] Result<EditorWindowMetrics> Metrics() const
    {
        if (IsIconic(Handle) != FALSE)
        {
            return EditorWindowMetrics{};
        }
        const auto framebuffer = app::detail::Win32ClientPixels(Handle);
        if (!framebuffer)
        {
            return std::unexpected(framebuffer.error());
        }
        const auto dpi = GetDpiForWindow(Handle);
        if (dpi == 0)
        {
            return app::detail::WindowError();
        }
        const auto scale = static_cast<float>(dpi) / USER_DEFAULT_SCREEN_DPI;
        return EditorWindowMetrics{
            .LogicalWidth = static_cast<float>(framebuffer->Width) / scale,
            .LogicalHeight = static_cast<float>(framebuffer->Height) / scale,
            .DpiScale = scale,
            .Framebuffer = *framebuffer,
        };
    }

private:
    HINSTANCE Instance{};
    HWND Handle{};
    ATOM Class{};
};

[[nodiscard]] bool PumpEditorEvents(EditorInput& input)
{
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != FALSE)
    {
        if (message.message == WM_QUIT)
        {
            return false;
        }
        input.Dispatch(message);
    }
    return true;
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
           error == MakeRendererError(RendererStage::kScene, RendererError::kBusy);
}

[[nodiscard]] DirtyChoice ConfirmCloseWithoutGraphics(HWND window)
{
    const auto choice = MessageBoxW(window, L"Graphics unavailable. Save changes before closing?", kWindowTitle,
                                    MB_YESNOCANCEL | MB_ICONWARNING);
    switch (choice)
    {
    case IDYES:
        return DirtyChoice::kSave;
    case IDNO:
        return DirtyChoice::kDiscard;
    default:
        return DirtyChoice::kCancel;
    }
}

[[nodiscard]] pg::Status RunEditorFrames(engine::EngineHost& host, const EditorWindow& window, RendererSession& session,
                                         EditorInput& input, const EditorProject& project,
                                         std::optional<std::string_view> initialScene)
{
    EditorAssetIndex assets;
    EditorPanels panels;
    EditorOverlay overlay;
    SceneDocumentSession documents(host, assets, project.Directory, project.Schema, project.GameModule);
    EditorScenePreview preview;
    EditorScenePreview game;
    EditorPlay play;
    engine::HostOperationReport hostReport;
    panels.ShowRefreshResult(assets.RefreshProject(project.Directory, project.DeclaredAssets));
    if (initialScene)
    {
        panels.ShowOpenResult(*initialScene, documents.OpenScene(*initialScene, DirtyChoice::kAsk));
    }

    SurfaceId attachment;
    PixelSize attachedSize{};
    std::uint64_t surfaceGeneration{};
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
            input.GiveEditorFocus();
        }
        graphicsUnavailable = true;
        restartRenderer = true;
        play.ResetClock();
        const auto title =
            std::format(L"{} - recovering graphics ({:x}/{})", kWindowTitle, error.Domain().Value(), error.Code());
        SetWindowTextW(window.Get(), title.c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    };
    const auto stop = [&] -> pg::Status
    {
        if (const auto detached = game.Detach(session); !detached)
        {
            return detached;
        }
        return play.FinishStop(*documents.Play(), hostReport);
    };

    const auto run = [&] -> pg::Status
    {
        while (PumpEditorEvents(input))
        {
            if (input.TakeCloseRequest())
            {
                play.RequestClose(documents);
                if (play.ConfirmingClose() && IsIconic(window.Get()) != FALSE)
                {
                    ShowWindow(window.Get(), SW_RESTORE);
                }
                if (play.ConfirmingClose() && graphicsUnavailable)
                {
                    const auto resolved = play.ResolveClose(documents, ConfirmCloseWithoutGraphics(window.Get()));
                    panels.ShowSaveResult(documents.Key(), resolved);
                    if (!resolved)
                    {
                        MessageBoxW(window.Get(), L"Saving failed. Your edits are still open.", kWindowTitle,
                                    MB_OK | MB_ICONERROR);
                    }
                    if (!play.Closing())
                    {
                        input.CancelClose();
                        static_cast<void>(panels.TakeCloseChoice());
                        if (!ImGui::GetCurrentContext()->OpenPopupStack.empty())
                        {
                            ImGui::ClosePopupToLevel(0, true);
                        }
                    }
                }
            }
            if (play.Closing())
            {
                break;
            }
            if (restartRenderer)
            {
                attachment = {};
                if (const auto restarted =
                        EditorScenePreview::RestartRenderer(session, project.Renderer, preview, game);
                    !restarted)
                {
                    retryGraphics(restarted.error());
                    continue;
                }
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
            const auto metrics = window.Metrics();
            if (!metrics)
            {
                return std::unexpected(metrics.error());
            }
            const auto size = metrics->Framebuffer;
            if (attachment.IsValid() && (attachedSize.Width != size.Width || attachedSize.Height != size.Height))
            {
                if (const auto detached = session.Detach(attachment); !detached)
                {
                    retryGraphics(detached.error());
                    continue;
                }
                attachment = {};
            }
            if (size.Width == 0 || size.Height == 0)
            {
                play.ResetClock();
                if (play.Mode() == EditorPlay::State::kStopping)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds{1});
                }
                else if (WaitMessage() == FALSE)
                {
                    return Win32WindowError();
                }
                continue;
            }
            if (!attachment.IsValid())
            {
                attachment = SurfaceId{++surfaceGeneration};
                const NativeSurface surface{Win32Surface{.Window = window.Get()}};
                if (const auto attached = session.Attach(attachment, surface, size); !attached)
                {
                    retryGraphics(attached.error());
                    continue;
                }
                attachedSize = size;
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
                const auto stepped = play.Step(*scene, EditorPlay::Clock::now(), input.GameKeys());
                if (!stepped)
                {
                    panels.ShowPlayDiagnostic(
                        PlayError("Could not advance play for", documents.Key(), stepped.error()));
                }
                else if (*stepped)
                {
                    input.ConsumeGameKeys();
                }
                if (play.Mode() == EditorPlay::State::kPlaying)
                {
                    [[maybe_unused]] const auto synced = game.Sync(session, scene->PlayWorld());
                    drawable = game.Drawable();
                    viewDiagnostic = game.Diagnostic();
                }
                else
                {
                    input.EndPlay();
                }
            }
            else if (scene != nullptr && play.Mode() == EditorPlay::State::kEditing)
            {
                viewDiagnostic = SceneDiagnostic(assets, scene->PreviewReport(), preview.Diagnostic());
            }

            input.NewFrame(*metrics);
            const auto dockspace = panels.Draw(assets, &documents, viewDiagnostic, play.Mode(), play.ConfirmingClose());
            ImGui::Render();
            input.SetSceneHitRegion(dockspace);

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

            const auto draw = overlay.Prepare(*ImGui::GetDrawData(), size, device);
            if (!draw)
            {
                retryGraphics(session.DeviceLostError().value_or(draw.error()));
                continue;
            }
            const auto frame = session.PresentOverlay(drawable, ViewForScene(dockspace), kSceneBackground, *draw);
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
                    SetWindowTextW(window.Get(), kWindowTitle);
                    graphicsUnavailable = false;
                }
            }
            else if (*frame == FrameResult::kReattach)
            {
                attachment = {};
            }
            const auto action = panels.TakePlayAction();
            const auto refresh = panels.TakeRefreshRequest();
            const auto open = panels.TakeOpenRequest();
            if (const auto choice = panels.TakeCloseChoice())
            {
                panels.ShowSaveResult(documents.Key(), play.ResolveClose(documents, *choice));
                if (!play.Closing())
                {
                    input.CancelClose();
                }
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
                    input.EndPlay();
                    play.RequestStop();
                }
                else if (const auto conflict = documents.CurrentIdentityConflict())
                {
                    panels.ShowPlayConflict(*conflict);
                }
                else
                {
                    scene::SceneReport report;
                    if (const auto started = play.Start(*scene, report, EditorPlay::Clock::now()); started)
                    {
                        panels.ShowPlayDiagnostic({});
                        gameScope = report.World;
                        [[maybe_unused]] const auto bound = game.Bind(host, session, gameScope);
                        play.ResetClock();
                        input.BeginPlay();
                    }
                    else
                    {
                        panels.ShowPlayDiagnostic(SceneDiagnostic(
                            assets, report, PlayError("Could not start play for", documents.Key(), started.error())));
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
    input.EndPlay();
    play.RequestStop();
    const auto closed = [&] -> pg::Status
    {
        if (restartRenderer)
        {
            attachment = {};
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
    const auto detached = attachment.IsValid() ? session.Detach(attachment) : pg::Status{};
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
    EditorWindow window;
    EditorInput input;
    if (const auto created = window.Create(input); !created)
    {
        return created;
    }
    if (!input.Open(window.Get()))
    {
        return app::detail::WindowError();
    }

    auto& session = **borrow;
    if (const auto opened = session.Open(project.Renderer); !opened)
    {
        return opened;
    }
    ShowWindow(window.Get(), SW_SHOW);
    const auto frames = RunEditorFrames(host, window, session, input, project, initialScene);
    const auto closed = session.Close();
    return frames ? closed : frames;
}
} // namespace pg::editor
