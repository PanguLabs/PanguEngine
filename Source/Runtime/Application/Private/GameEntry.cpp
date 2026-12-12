#include "GraphicsApplication.h"
#include <GameEntry.h>
#include <PanguPlatform.h>

#include <EngineHost.h>
#include <HostOperation.h>
#include <HostServiceAccess.h>
#include <ModuleError.h>
#include <ModuleIdentity.h>
#include <PanguApplication.h>
#include <RendererTypes.h>
#include <Result.h>
#include <ScopeAccess.h>

#include <expected>
#include <string_view>
#include <utility>

namespace pg::app
{
GameEntry::~GameEntry() = default;

Status GameEntry::Start(std::string_view project, std::string_view scene) noexcept
{
    return Implementation->Start(project, scene);
}

Status GameEntry::StartWorld(engine::EngineHost& host) noexcept
{
    if (!Implementation->UsesWorld())
    {
        return {};
    }
    if (WorldHost != nullptr)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
    }
    engine::HostOperationReport report;
    const auto context = host.CreateContext(report);
    if (!context)
    {
        return std::unexpected(context.error());
    }
    WorldHost = &host;
    Context = *context;
    const auto world = host.CreateWorld(Context, report);
    if (!world)
    {
        return std::unexpected(world.error());
    }
    return Implementation->BindWorld(host, *world);
}

Status GameEntry::FinishWorld() noexcept
{
    if (WorldHost == nullptr)
    {
        return {};
    }
    engine::HostOperationReport report;
    const auto begun = WorldHost->BeginCloseScope(Context, report);
    const auto closed = WorldHost->TryFinishCloseScope(Context, report);
    if (closed)
    {
        WorldHost = nullptr;
        Context = {};
    }
    return begun ? closed : begun;
}

Result<LoopControl> GameEntry::Frame(GraphicsContext& graphics) noexcept { return Implementation->Frame(graphics); }

void GameEntry::Stop() noexcept { Implementation->Stop(); }

const renderer::IndexedQuad* GameEntry::GetQuad() const noexcept { return Implementation->GetQuad(); }

Result<module::ScopeBorrow<GameEntry>> detail::BorrowGameEntry(const engine::EngineHost& host,
                                                               module::ModuleId owner) noexcept
{
    const auto access = engine::detail::HostResourceAccess::Acquire<GameEntry>(
        host, {.Scope = host.HostScope(), .Owner = owner, .Declaration = kGameEntryDeclaration});
    if (!access)
    {
        return std::unexpected(access.error());
    }
    return access->TryBorrow();
}

namespace
{
Status WithGameEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project, std::string_view scene,
                     const auto& loop) noexcept
{
    const auto entry = detail::BorrowGameEntry(host, owner);
    if (!entry)
    {
        return std::unexpected(entry.error());
    }
    if (const auto started = (*entry)->Start(project, scene); !started)
    {
        return started;
    }
    const auto world = (*entry)->StartWorld(host);
    const auto result = world ? loop(**entry) : world;
    const auto retired = (*entry)->FinishWorld();
    (*entry)->Stop();
    return result ? retired : result;
}
} // namespace

Status RunGame(engine::EngineHost& host, module::ModuleId owner, std::string_view project, std::string_view scene,
               GameLoop& loop, renderer::RendererOpenDesc desc) noexcept
{
    return WithGameEntry(host, owner, project, scene,
                         [&](GameEntry& entry) { return loop(host, entry, std::move(desc)); });
}

#if PG_PLATFORM_ANDROID
Status detail::RunActivityEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                                std::string_view scene, GraphicsApplicationPlatform& platform,
                                renderer::RendererOpenDesc desc) noexcept
{
    return WithGameEntry(host, owner, project, scene,
                         [&](GameEntry& entry) { return RunGameGraphics(host, platform, entry, std::move(desc)); });
}
#endif
} // namespace pg::app
