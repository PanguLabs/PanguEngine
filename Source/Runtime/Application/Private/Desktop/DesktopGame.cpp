#include "DesktopGame.h"
#ifdef PG_ORIGIN_ASSET_OBSERVATION
#include "OriginAssetObservation.h"
#endif
#include "../GameEntryAccess.h"
#include "../GraphicsApplication.h"
#include "DesktopDrawable.h"
#include "DesktopEvents.h"
#include "DesktopInput.h"
#include "DesktopSurface.h"
#include "Error.h"
#include "GameEntry.h"
#include "GameInput.h"
#include "GamepadSource.h"
#include "ModuleIdentity.h"
#include "PanguApplication.h"
#include "RendererTypes.h"
#include "Result.h"
#include "Window.h"
#include "WindowTypes.h"
#include <HostError.h>
#include <InputAssets.h>
#include <ModuleError.h>
#include <PanguPlatform.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio> // IWYU pragma: keep
#include <cstdlib>
#include <expected>
#include <memory>
#if PG_PLATFORM_LINUX
#include <optional>
// glibc 的 secure_getenv 由该头声明。
// NOLINTNEXTLINE(modernize-deprecated-headers)
#include <stdlib.h>
#endif
#include <print>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace pg::app::detail
{
namespace
{
class NativeGameWindow final : public GameWindowDriver
{
public:
    Status Open(const window::Settings& settings, DesktopEvents& events) override
    {
        return Window.Open(settings, window::Role::kGame, events);
    }
    Status Pump(DesktopEvents& /*events*/) override { return Window.Pump(); }
    Status Wait() override { return Window.Wait(std::chrono::milliseconds{16}); }
    Status Close() override { return Window.Close(); }
    Result<Drawable> Borrow() override { return BorrowDrawable(Window); }
    Status Apply(std::uint64_t token, const window::Control& command) override { return Window.Apply(token, command); }
    [[nodiscard]] window::Metrics Current() const noexcept override { return Window.Current(); }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return Window.Supported(); }

private:
    window::Window Window;
};
#if PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
bool TraceWindowEvents()
{
#if PG_PLATFORM_MACOS
    // 观测开关在进程启动时设置，桌面入口从主线程读取，运行期间不修改环境。
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    static const bool kEnabled = std::getenv("PANGU_TRACE_WINDOW_EVENTS") != nullptr;
#else
    static const bool kEnabled = secure_getenv("PANGU_TRACE_WINDOW_EVENTS") != nullptr;
#endif
    return kEnabled;
}

void TraceWindowEvent(window::EventKind kind)
{
    // 与验收 Game 的计数写入同一日志，保留真实事件与模拟、呈现的先后顺序。
    if (!TraceWindowEvents())
    {
        return;
    }
    switch (kind)
    {
    case window::EventKind::kFocusLost:
        std::puts("window-focus-lost");
        break;
    case window::EventKind::kMinimized:
        std::puts("window-suspended");
        break;
    case window::EventKind::kRestored:
#if PG_PLATFORM_MACOS
        std::println("window-restored t-us={}", std::chrono::duration_cast<std::chrono::microseconds>(
                                                    std::chrono::steady_clock::now().time_since_epoch())
                                                    .count());
#else
        std::puts("window-restored");
#endif
        break;
    default:
        return;
    }
    std::fflush(stdout);
}
#endif
bool Busy(Error error)
{
    return error == module::MakeModuleError(module::ModuleError::kBusy) ||
           error == engine::MakeHostError(engine::HostError::kBusy) ||
           (error.Domain() == renderer::kRendererErrorDomain &&
            renderer::GetRendererCause(error) == renderer::RendererError::kBusy);
}
Status Retry(const auto& operation)
{
    auto result = operation();
    while (!result && Busy(result.error()))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
        result = operation();
    }
    return result;
}
} // namespace
DesktopGame::DesktopGame(window::Settings settings)
    : Settings(std::move(settings))
    , Native(std::make_unique<NativeGameWindow>())
    , Driver(Native.get())
    , Pads(&Gamepads)
{
}
DesktopGame::DesktopGame(window::Settings settings, GameWindowDriver& window, GamepadSource& pads,
                         renderer::RendererSession& session)
    : Settings(std::move(settings))
    , Driver(&window)
    , Pads(&pads)
    , Injected(&session)
{
}
Status DesktopGame::Run(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                        std::string_view scene, renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe,
                        const input::MappingBundle& inputs)
{
    if (const auto started = Game.Start(host, Desktop.System(), inputs, false); !started)
    {
        std::println(stderr, "Game input {}: {}", project, Desktop.System().LastDiagnostic());
        return started;
    }
    const auto result = RunWithEntry(host, owner, project, scene, recipe, [&](GameEntry& entry)
                                     { return RunGameGraphics(host, *this, entry, std::move(desc)); });
    Game.FinishStop();
    return result ? Game.StopStatus() : result;
}
Status DesktopGame::RunFixture(const engine::EngineHost& host, GameEntry& entry) noexcept
{
    const input::MappingBundle empty{};
    if (auto started = Game.Start(host, Desktop.System(), empty, false); !started)
    {
        return started;
    }
    const auto result = RunGameGraphics(host, *this, entry);
    Game.FinishStop();
    return result ? Game.StopStatus() : result;
}
Status DesktopGame::Run(renderer::RendererSession& session, GameEntry& entry, renderer::RendererOpenDesc desc) noexcept
{
#if PG_PLATFORM_MACOS
    // 覆盖窗口与渲染会话的初始化及退休，并在 Frames 内逐轮排空临时对象。
    @autoreleasepool
    {
#endif
        if (auto opened = Driver->Open(Settings, Events); !opened)
        {
            return opened;
        }
        desc.Quad = entry.GetQuad();
        Status result;
#if PG_PLATFORM_LINUX
        std::optional<Drawable> presentation;
        if (Injected == nullptr)
        {
            auto borrowed = Driver->Borrow();
            if (borrowed)
            {
                // 设备选择和后续 Reopen 使用同一个由宿主保活的 Wayland 表面。
                presentation = *borrowed;
                desc.PresentationSurface = &presentation->Surface;
            }
            else
            {
                result = std::unexpected(borrowed.error());
            }
        }
#endif
        GraphicsApplication graphics((Injected != nullptr) ? *Injected : session, std::move(desc));
        auto& surface = graphics.GetSurface();
#if PG_PLATFORM_MACOS
        // Open 安装事件接收器时，初始窗口状态已经确定。
        if (Driver->Current().Minimized)
        {
            result = Desktop.Suspend(PauseReason::kMinimized, true);
        }
#endif
        if (result)
        {
            result = Desktop.Attach(Game, *Driver);
        }
        if (result)
        {
            surface.BindRequests(&Game.Queue());
            if (Driver->Current().Focused)
            {
                result = Desktop.Focus(Game.Context());
            }
        }
        if (result)
        {
            result = graphics.Open();
        }
        if (result)
        {
            result = Frames(graphics, entry);
#ifdef PG_ORIGIN_ASSET_OBSERVATION
            if (const auto retired = project::FinishOriginObservation(); !retired && result)
            {
                result = retired;
            }
#endif
        }
        surface.BindRequests(nullptr);
        // Stop 在原生窗口仍有效时撤销捕获和相对模式。
        Game.BeginStop();
        const auto retired = Retry([&] { return entry.FinishWorld(); });
        bool closeAttempted{};
        const auto tryClose = [&]
        {
            return surface.TryClose(true,
                                    [&]
                                    {
                                        closeAttempted = true;
                                        return Driver->Close();
                                    });
        };
        const auto detached = Retry(tryClose);
        const auto closed = graphics.Close();
        if (!closeAttempted)
        {
            // 会话线程的 Close 即使报告设备丢失也会释放绑定。再由 Detach 确认，再次遇忙仍保活窗口。
            const auto fallback = Retry(tryClose);
            if (!fallback && result && retired)
            {
                return fallback;
            }
        }
        if (!result)
        {
            return result;
        }
        if (!retired)
        {
            return retired;
        }
        return detached || renderer::IsSurfaceRetirementPending(detached.error()) ? closed : detached;
#if PG_PLATFORM_MACOS
    }
#endif
}
Status DesktopGame::Dispatch()
{
    for (const auto& event : Events.Drain())
    {
        if (auto status = Desktop.Dispatch(event, Game.Context()); !status)
        {
            return status;
        }
        if (const auto* message = std::get_if<window::WindowEvent>(&event);
            (message != nullptr) &&
            (message->NativeGeneration == 0 || message->NativeGeneration == Driver->Current().Id))
        {
#if PG_PLATFORM_LINUX || PG_PLATFORM_MACOS
            TraceWindowEvent(message->Kind);
#endif
            if (message->Kind == window::EventKind::kCloseRequested ||
                message->Kind == window::EventKind::kSurfaceInvalidated)
            {
                Closing = true;
            }
        }
    }
    return {};
}
Status DesktopGame::Frames(GraphicsApplication& graphics, GameEntry& entry)
{
    using Clock = std::chrono::steady_clock;
    auto previous = Clock::now();
    auto& controller = *Desktop.Controller();
    while (!Closing)
    {
#if PG_PLATFORM_MACOS
        @autoreleasepool
        {
#endif
            if (auto status = Driver->Pump(Events); !status)
            {
                return status;
            }
            if (auto status = Dispatch(); !status)
            {
                return status;
            }
            if (auto status = Events.PollGamepads(*Pads); !status)
            {
                return status;
            }
            if (auto status = Dispatch(); !status)
            {
                return status;
            }
            if (Closing)
            {
                break;
            }
            if (auto status = controller.Drain(); !status)
            {
                return status;
            }
            if (controller.TakeExit())
            {
                break;
            }
            // Apply 可能同步产生尺寸、焦点和确认消息，先按顺序派发再重建表面。
            if (auto status = Dispatch(); !status)
            {
                return status;
            }
            if (Closing)
            {
                break;
            }
            const auto before = Driver->Current();
            auto drawable = Driver->Borrow();
            if (!drawable)
            {
                return std::unexpected(drawable.error());
            }
            const auto ready = graphics.Sync(*drawable, Driver->Current().Id);
            if (!ready && !Busy(ready.error()) && !renderer::IsSurfaceRetirementPending(ready.error()))
            {
                return ready;
            }
            if (!ready || !Desktop.CanAdvance() || drawable->Size.Width == 0 || drawable->Size.Height == 0)
            {
                if (auto status = Driver->Wait(); !status)
                {
                    return status;
                }
                previous = Clock::now();
                continue;
            }
            // 合成器尚未请求新帧时只泵送事件，不能把每次唤醒都算作一次模拟步。
            // 帧节流不改变焦点或暂停状态，挂起、恢复及其时钟重置仍由窗口事件驱动。
            if (drawable->Surface.WaitingForFrame())
            {
                if (auto waited = Driver->Wait(); !waited)
                {
                    return waited;
                }
                // 短暂最小化可能只有 surface.leave/enter，不能把隐藏等待计入下一步。
                if (drawable->OutsideOutputs)
                {
                    previous = Clock::now();
                }
                continue;
            }
            const auto now = Clock::now();
            const bool reset = Desktop.TakeClockReset();
            if (reset)
            {
                previous = now;
            }
            const auto elapsed = std::max(now - previous, Clock::duration{1});
            previous = now;
#if PG_PLATFORM_MACOS
            if (reset && TraceWindowEvents())
            {
                std::println("window-resume-elapsed-us={}",
                             std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
                std::fflush(stdout);
            }
#endif
            const auto running = entry.AdvanceInput(std::chrono::duration<double>(elapsed).count(), Desktop.System(),
                                                    Game.Context(), Game.Requests());
            if (!running)
            {
                return std::unexpected(running.error());
            }
            if (auto status = controller.Drain(); !status)
            {
                return status;
            }
            if (controller.TakeExit() || !*running)
            {
                break;
            }
            if (auto status = Dispatch(); !status)
            {
                return status;
            }
            if (Closing)
            {
                break;
            }
            const auto after = Driver->Current();
            if (after.Id != before.Id || after.Framebuffer != before.Framebuffer || after.Minimized != before.Minimized)
            {
                drawable = Driver->Borrow();
                if (!drawable)
                {
                    return std::unexpected(drawable.error());
                }
                if (const auto sync = graphics.Sync(*drawable, after.Id); !sync)
                {
                    if (renderer::IsSurfaceRetirementPending(sync.error()))
                    {
                        if (const auto waited = Driver->Wait(); !waited)
                        {
                            return waited;
                        }
                        previous = Clock::now();
                        continue;
                    }
                    if (Busy(sync.error()))
                    {
                        continue;
                    }
                    return sync;
                }
            }
            if (!Desktop.CanAdvance() || drawable->Size.Width == 0 || drawable->Size.Height == 0)
            {
                continue;
            }
#ifdef PG_ORIGIN_ASSET_OBSERVATION
            const auto selected = project::OriginDrawEntry(entry);
            if (!selected)
            {
                return std::unexpected(selected.error());
            }
            const auto frame = graphics.Frame(**selected, *drawable);
#else
        const auto frame = graphics.Frame(entry, *drawable);
#endif
            if (!frame)
            {
                if (!renderer::IsSurfaceRetirementPending(frame.error()))
                {
                    return std::unexpected(frame.error());
                }
                if (const auto waited = Driver->Wait(); !waited)
                {
                    return waited;
                }
                previous = Clock::now();
                continue;
            }
            if (*frame == LoopControl::kStop)
            {
                break;
            }
#if PG_PLATFORM_MACOS
        }
#endif
    }
    return {};
}
} // namespace pg::app::detail
