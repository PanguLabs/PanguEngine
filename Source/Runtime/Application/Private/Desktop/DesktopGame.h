#pragma once
#include "../GraphicsApplication.h"
#include "DesktopInput.h"
#include "GameInput.h"
#include <PanguPlatform.h>

#ifdef __linux__
#include "LinuxGamepad.h"
#elif PG_PLATFORM_MACOS
#include "MacGamepad.h"
#endif

namespace pg::app::detail
{
class GameWindowDriver : public WindowDriver
{
public:
    [[nodiscard]] virtual Status Open(const window::Settings& settings, DesktopEvents& events) = 0;
    [[nodiscard]] virtual Status Pump(DesktopEvents& events) = 0;
    [[nodiscard]] virtual Status Wait() = 0;
    [[nodiscard]] virtual Status Close() = 0;
    [[nodiscard]] virtual Result<Drawable> Borrow() = 0;
};

class DesktopGame final : private GraphicsApplicationPlatform
{
public:
    explicit DesktopGame(window::Settings settings);
    DesktopGame(window::Settings settings, GameWindowDriver& window, GamepadSource& pads,
                renderer::RendererSession& session);
    [[nodiscard]] Status Run(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                             std::string_view scene, renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe,
                             const input::MappingBundle& inputs);

    [[nodiscard]] GraphicsApplicationPlatform& FixturePlatform() noexcept { return *this; }

private:
    [[nodiscard]] Status RunFixture(const engine::EngineHost& host, GameEntry& entry) noexcept override;
    [[nodiscard]] Status Run(renderer::RendererSession& session, GameEntry& entry,
                             renderer::RendererOpenDesc desc) noexcept override;
    [[nodiscard]] Status Frames(GraphicsApplication& graphics, GameEntry& entry);
    [[nodiscard]] Status Dispatch();
    window::Settings Settings;
    DesktopEvents Events;
    std::unique_ptr<GameWindowDriver> Native;
    PlatformGamepadSource Gamepads;
    GameWindowDriver* Driver;
    GamepadSource* Pads;
    renderer::RendererSession* Injected{};
    DesktopInput Desktop;
    GameInput Game;
    bool Closing{};
};
} // namespace pg::app::detail
