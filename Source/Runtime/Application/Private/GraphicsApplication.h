#pragma once

#include "NativeSurface.h"
#include "PlatformGame.h"
#include <PanguPlatform.h>

#include <GameEntry.h>
#include <RendererTypes.h>
#include <Result.h>
#include <ScopeAccess.h>

#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace pg::renderer
{
class RendererSession;
}

namespace pg::app::detail
{
class GraphicsApplication;

[[nodiscard]] PG_APPLICATION_API Result<module::ScopeBorrow<GameEntry>>
BorrowGameEntry(const engine::EngineHost& host, module::ModuleId owner) noexcept;

struct Drawable
{
    renderer::NativeSurface Surface;
    renderer::PixelSize Size;
};

class GraphicsApplicationPlatform
{
public:
    GraphicsApplicationPlatform(const GraphicsApplicationPlatform&) = delete;
    GraphicsApplicationPlatform& operator=(const GraphicsApplicationPlatform&) = delete;
    GraphicsApplicationPlatform(GraphicsApplicationPlatform&&) = delete;
    GraphicsApplicationPlatform& operator=(GraphicsApplicationPlatform&&) = delete;
    virtual ~GraphicsApplicationPlatform() = default;
    [[nodiscard]] virtual Status Run(renderer::RendererSession& session, GameEntry& entry,
                                     renderer::RendererOpenDesc desc) noexcept = 0;

protected:
    GraphicsApplicationPlatform() noexcept = default;
};

class PG_APPLICATION_API DesktopWindow : public GraphicsApplicationPlatform
{
public:
    DesktopWindow(const DesktopWindow&) = delete;
    DesktopWindow& operator=(const DesktopWindow&) = delete;
    DesktopWindow(DesktopWindow&&) = delete;
    DesktopWindow& operator=(DesktopWindow&&) = delete;
    ~DesktopWindow() override = default;

    // 无值表示请求关闭。最小化时报告零像素，窗口本身保活。
    [[nodiscard]] virtual Result<std::optional<Drawable>> Poll() noexcept = 0;
    [[nodiscard]] virtual Status WaitForEvent() noexcept = 0;
    [[nodiscard]] virtual std::span<const KeyTransition> KeyTransitions() const noexcept { return {}; }
    virtual void ClearKeyTransitions() noexcept {}
    [[nodiscard]] Status Run(renderer::RendererSession& session, GameEntry& entry,
                             renderer::RendererOpenDesc desc) noexcept override;

protected:
    DesktopWindow() noexcept = default;
    [[nodiscard]] Status RetireDrawable() noexcept;

private:
    friend PG_APPLICATION_API Status RunGraphicsSession(renderer::RendererSession& session, DesktopWindow& window,
                                                        GameEntry& entry, renderer::RendererOpenDesc desc) noexcept;
    GraphicsApplication* ActiveApplication{};
};

class GraphicsApplication final
{
public:
    explicit GraphicsApplication(renderer::RendererSession& session, renderer::RendererOpenDesc desc) noexcept
        : Session(session)
        , OpenDesc(std::move(desc))
    {
    }

    [[nodiscard]] PG_APPLICATION_API Status Open() noexcept;
    [[nodiscard]] PG_APPLICATION_API Status Close() noexcept;
    [[nodiscard]] PG_APPLICATION_API Result<LoopControl> Frame(GameEntry& entry, const Drawable& drawable) noexcept;
    [[nodiscard]] Status Run(DesktopWindow& window, GameEntry& entry) noexcept;
    [[nodiscard]] Result<FrameResult> Present(auto draw) noexcept;
    [[nodiscard]] Status Reopen() noexcept;
    [[nodiscard]] PG_APPLICATION_API Status RetireDrawable() noexcept;

private:
    friend class pg::app::GraphicsContext;
    [[nodiscard]] Status RunFrames(DesktopWindow& window, GameEntry& entry) noexcept;
    [[nodiscard]] Status SynchronizeDrawable(const Drawable& drawable) noexcept;

    // 外层 ScopeBorrow 在整个 GraphicsApplication 生命周期内保持有效。
    renderer::RendererSession& Session; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
    renderer::RendererOpenDesc OpenDesc;
    std::optional<Drawable> CurrentDrawable;
    std::optional<Error> FrameFailure;
    renderer::SurfaceId Attached;
    renderer::PixelSize AttachedSize{};
    std::uint64_t Generation{};
};

[[nodiscard]] PG_APPLICATION_API Status RunGraphicsApplication(GraphicsApplicationPlatform& platform,
                                                               GameEntry& entry) noexcept;
#if PG_PLATFORM_ANDROID
[[nodiscard]] PG_APPLICATION_API Status RunActivityEntry(engine::EngineHost& host, module::ModuleId owner,
                                                         std::string_view project, std::string_view scene,
                                                         GraphicsApplicationPlatform& platform,
                                                         renderer::RendererOpenDesc desc) noexcept;
[[nodiscard]] PG_APPLICATION_API Status RunActivityEntry(engine::EngineHost& host, module::ModuleId owner,
                                                         std::string_view project, std::string_view scene,
                                                         GraphicsApplicationPlatform& platform,
                                                         renderer::RendererOpenDesc desc,
                                                         const scene::SceneRecipe* recipe) noexcept;
#endif
[[nodiscard]] PG_APPLICATION_API Status RunGameGraphics(const engine::EngineHost& host,
                                                        GraphicsApplicationPlatform& platform, GameEntry& entry,
                                                        renderer::RendererOpenDesc desc = {}) noexcept;
[[nodiscard]] PG_APPLICATION_API Status RunGraphicsSession(renderer::RendererSession& session, DesktopWindow& window,
                                                           GameEntry& entry,
                                                           renderer::RendererOpenDesc desc = {}) noexcept;
PG_APPLICATION_API int GraphicsExitCode(Status outcome) noexcept;
} // namespace pg::app::detail
