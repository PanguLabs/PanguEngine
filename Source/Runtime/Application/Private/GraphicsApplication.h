#pragma once

#include "Desktop/DesktopSurface.h" // IWYU pragma: export
#include "PlatformGame.h"
#include <PanguPlatform.h>

#include <GameEntry.h>
#include <ModuleDescriptor.h>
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

class GraphicsApplicationPlatform
{
public:
    GraphicsApplicationPlatform(const GraphicsApplicationPlatform&) = delete;
    GraphicsApplicationPlatform& operator=(const GraphicsApplicationPlatform&) = delete;
    GraphicsApplicationPlatform(GraphicsApplicationPlatform&&) = delete;
    GraphicsApplicationPlatform& operator=(GraphicsApplicationPlatform&&) = delete;
    virtual ~GraphicsApplicationPlatform() = default;
    [[nodiscard]] virtual Status RunFixture(const engine::EngineHost& host, GameEntry& entry) noexcept;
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
        , Surface(session)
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
    [[nodiscard]] DesktopSurface& GetSurface() noexcept { return Surface; }
    [[nodiscard]] Status Sync(const Drawable& drawable, std::uint64_t generation) noexcept
    {
        NativeGeneration = generation;
        return Surface.Sync(drawable, generation);
    }

private:
    friend class pg::app::GraphicsContext;
    [[nodiscard]] Status RunFrames(DesktopWindow& window, GameEntry& entry) noexcept;

    // 外层 ScopeBorrow 在整个 GraphicsApplication 生命周期内保持有效。
    renderer::RendererSession& Session; // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
    DesktopSurface Surface;
    std::uint64_t NativeGeneration{1};
    renderer::RendererOpenDesc OpenDesc;
    std::optional<Drawable> CurrentDrawable;
    std::optional<Error> FrameFailure;
    // 同一应用帧里的后续绘制请求复用错误，下一帧才重试退役。
    std::optional<Error> FrameRetirementFailure;
};

[[nodiscard]] PG_APPLICATION_API Status
RunGraphicsApplication(GraphicsApplicationPlatform& platform, GameEntry& entry,
                       std::span<const module::QueryModuleFn> platformQueries = {}) noexcept;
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
inline Status GraphicsApplicationPlatform::RunFixture(const engine::EngineHost& host, GameEntry& entry) noexcept
{
    return RunGameGraphics(host, *this, entry);
}
PG_APPLICATION_API int GraphicsExitCode(Status outcome) noexcept;
} // namespace pg::app::detail
