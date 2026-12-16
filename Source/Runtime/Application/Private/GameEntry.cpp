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
#include <SceneContent.h>
#include <SceneGraph.h>
#include <SceneWorldPreparation.h>
#include <ScopeAccess.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>

#include <cstdio>
#include <expected>
#include <print>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::app
{
GameEntry::~GameEntry() = default;

Status GameEntry::Start(std::string_view project, std::string_view scene) noexcept
{
    return Implementation->Start(project, scene);
}

Status GameEntry::StartWorld(engine::EngineHost& host) noexcept
{
    return StartWorld(host, module::ModuleId(), nullptr);
}

Status GameEntry::StartWorld(engine::EngineHost& host, const scene::SceneRecipe& recipe) noexcept
{
    return StartWorld(host, module::ModuleId(), &recipe);
}

Status GameEntry::StartWorld(engine::EngineHost& host, module::ModuleId owner,
                             const scene::SceneRecipe* recipe) noexcept
{
    if (recipe == nullptr && !Implementation->UsesWorld())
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
    const auto bound = Implementation->BindWorld(host, *world);
    if (!bound)
    {
        return bound;
    }
    if (const auto prepared = scene::PrepareSceneWorld(host, owner, *world); !prepared)
    {
        return prepared;
    }
    if (recipe == nullptr)
    {
        return {};
    }
    const auto externals = scene::ResolveSceneBindings(host, owner, *world, *recipe);
    if (!externals)
    {
        return std::unexpected(externals.error());
    }
    const auto access = ecs::AcquireWorld(host, *world);
    if (!access)
    {
        return std::unexpected(access.error());
    }
    const auto borrowed = access->TryBorrow();
    if (!borrowed)
    {
        return std::unexpected(borrowed.error());
    }
    std::vector<scene::InstanceBinding> published;
    scene::SceneReport content;
    const auto loaded = scene::LoadSceneRecipe((*borrowed)->Scenes(), *recipe, published, content, *externals);
    if (!loaded)
    {
        for (const auto& issue : content.Issues)
        {
            std::println(stderr, "Game scene issue {}", scene::FormatContentIssue(issue));
        }
        std::println(stderr, "Game scene {:016x}{:016x} could not load: domain={:x} code={}", content.Asset.High,
                     content.Asset.Low, loaded.error().Domain().Value(), loaded.error().Code());
    }
    else
    {
        SimulationWorld = *access;
    }
    return loaded;
}

Status GameEntry::FinishWorld() noexcept
{
    if (WorldHost == nullptr)
    {
        return {};
    }
    SimulationWorld.reset();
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

Result<bool> GameEntry::AdvanceSimulation(double deltaSeconds, std::span<const KeyTransition> keys) noexcept
{
    if (!SimulationWorld)
    {
        return true;
    }
    const auto world = SimulationWorld->TryBorrow();
    if (!world)
    {
        return std::unexpected(world.error());
    }
    return app::AdvanceSimulation(**world, deltaSeconds, keys);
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
                     const scene::SceneRecipe* recipe, const auto& loop) noexcept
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
    const auto world = (*entry)->StartWorld(host, owner, recipe);
    const auto result = world ? loop(**entry) : world;
    const auto retired = (*entry)->FinishWorld();
    (*entry)->Stop();
    return result ? retired : result;
}
} // namespace

Status RunGame(engine::EngineHost& host, module::ModuleId owner, std::string_view project, std::string_view scene,
               GameLoop& loop, renderer::RendererOpenDesc desc) noexcept
{
    return RunGame(host, owner, project, scene, loop, std::move(desc), nullptr);
}

Status RunGame(engine::EngineHost& host, module::ModuleId owner, std::string_view project, std::string_view scene,
               GameLoop& loop, renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe) noexcept
{
    return WithGameEntry(host, owner, project, scene, recipe,
                         [&](GameEntry& entry) { return loop(host, entry, std::move(desc)); });
}

#if PG_PLATFORM_ANDROID
Status detail::RunActivityEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                                std::string_view scene, GraphicsApplicationPlatform& platform,
                                renderer::RendererOpenDesc desc) noexcept
{
    return RunActivityEntry(host, owner, project, scene, platform, std::move(desc), nullptr);
}

Status detail::RunActivityEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                                std::string_view scene, GraphicsApplicationPlatform& platform,
                                renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe) noexcept
{
    return WithGameEntry(host, owner, project, scene, recipe,
                         [&](GameEntry& entry) { return RunGameGraphics(host, platform, entry, std::move(desc)); });
}
#endif
} // namespace pg::app
