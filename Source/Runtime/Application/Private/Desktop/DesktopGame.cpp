#include "DesktopGame.h"
#include "../GameEntryAccess.h"
#include "../GraphicsApplication.h"
#include "DesktopEvents.h"
#include "DesktopSurface.h"
#include "Error.h"
#include "GameEntry.h"
#include "GameInput.h"
#include "GamepadSource.h"
#include "ModuleIdentity.h"
#include "PanguApplication.h"
#include "RendererTypes.h"
#include "Result.h"
#include "Win32Drawable.h"
#include "Window.h"
#include "WindowTypes.h"
#include <HostError.h>
#include <InputAssets.h>
#include <ModuleError.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <memory>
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
    if (auto opened = Driver->Open(Settings, Events); !opened)
    {
        return opened;
    }
    desc.Quad = entry.GetQuad();
    GraphicsApplication graphics((Injected != nullptr) ? *Injected : session, std::move(desc));
    auto& surface = graphics.GetSurface();
    auto result = Desktop.Attach(Game, *Driver);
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
    }
    surface.BindRequests(nullptr);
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
    return detached ? closed : detached;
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
            (message->NativeGeneration == 0 || message->NativeGeneration == Driver->Current().Id) &&
            (message->Kind == window::EventKind::kCloseRequested ||
             message->Kind == window::EventKind::kSurfaceInvalidated))
        {
            Closing = true;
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
        if (!ready && !Busy(ready.error()))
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
        const auto now = Clock::now();
        if (Desktop.TakeClockReset())
        {
            previous = now;
        }
        const auto elapsed = std::max(now - previous, Clock::duration{1});
        previous = now;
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
        if (after.Framebuffer != before.Framebuffer || after.Minimized != before.Minimized)
        {
            drawable = Driver->Borrow();
            if (!drawable)
            {
                return std::unexpected(drawable.error());
            }
            if (const auto sync = graphics.Sync(*drawable, after.Id); !sync)
            {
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
        const auto frame = graphics.Frame(entry, *drawable);
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (*frame == LoopControl::kStop)
        {
            break;
        }
    }
    return {};
}
} // namespace pg::app::detail
