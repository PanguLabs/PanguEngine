#include "GameEntryAccess.h"
#include "GraphicsApplication.h"
#include "InputContext.h"
#include "WindowRequests.h"
#include <GameEntry.h>
#include <PanguPlatform.h>

#if PG_PLATFORM_ANDROID || defined(PG_ORIGIN_ASSET_OBSERVATION)
#include "MobileObservation.h"
#endif
#if PG_PLATFORM_ANDROID
#include "MobileInputSession.h"
#include <InputAssets.h>
#include <format>
#endif

#include <EngineHost.h>
#include <HostError.h>
#include <HostOperation.h>
#include <HostServiceAccess.h>
#include <InputSystem.h>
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

#include <cstdio> // IWYU pragma: keep
#include <expected>
#include <functional>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::app
{
#if PG_PLATFORM_ANDROID || defined(PG_ORIGIN_ASSET_OBSERVATION)
namespace
{
detail::MobileObservation*& MobileObservationSlot() noexcept
{
    thread_local detail::MobileObservation* observer{};
    return observer;
}
} // namespace

void detail::BindMobileObservation(MobileObservation* observer) noexcept { MobileObservationSlot() = observer; }

detail::MobileObservation* detail::GetMobileObservation() noexcept { return MobileObservationSlot(); }
#endif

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
#if PG_PLATFORM_ANDROID || defined(PG_ORIGIN_ASSET_OBSERVATION)
        if (auto* const observer = detail::GetMobileObservation())
        {
            observer->Loaded(**borrowed, published);
        }
#endif
    }
    return loaded;
}

Status GameEntry::FinishWorld() noexcept
{
    if (WorldHost == nullptr)
    {
        return {};
    }
#if PG_PLATFORM_ANDROID
    if (SimulationWorld)
    {
        if (auto* const observer = detail::GetMobileObservation())
        {
            observer->Stopping();
        }
    }
#endif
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

Result<bool> GameEntry::AdvanceInput(double deltaSeconds, input::InputSystem& system, input::ContextId id,
                                     WindowRequests requests) noexcept
{
    if (!SimulationWorld)
    {
        // 纯渲染场景仍须消费本帧的输入，允许后续 Frame 继续执行。
        if (const auto step = system.BeginStep(id); !step)
        {
            return std::unexpected(step.error());
        }
        if (const auto ended = system.EndStep(id); !ended)
        {
            return std::unexpected(ended.error());
        }
        return true;
    }
    const auto world = SimulationWorld->TryBorrow();
    if (!world)
    {
        return std::unexpected(world.error());
    }
#if PG_PLATFORM_ANDROID
    if (auto* const observer = detail::GetMobileObservation())
    {
        observer->Context(&system, id);
    }
#endif
    const auto advanced = app::AdvanceInputSimulation(**world, deltaSeconds, system, id, std::move(requests));
#if PG_PLATFORM_ANDROID || defined(PG_ORIGIN_ASSET_OBSERVATION)
    if (advanced)
    {
        if (auto* const observer = detail::GetMobileObservation())
        {
            observer->Advanced(**world, deltaSeconds);
        }
    }
#endif
    return advanced;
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
                     const scene::SceneRecipe* recipe, const auto& loop, bool waitForWorld = false) noexcept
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
    auto retired = (*entry)->FinishWorld();
    while (waitForWorld && !retired &&
           (retired.error() == module::MakeModuleError(module::ModuleError::kBusy) ||
            retired.error() == engine::MakeHostError(engine::HostError::kBusy)))
    {
        std::this_thread::yield();
        retired = (*entry)->FinishWorld();
    }
    (*entry)->Stop();
    return result ? retired : result;
}
} // namespace

Status detail::RunWithEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                            std::string_view scene, const scene::SceneRecipe* recipe,
                            const std::function<Status(GameEntry&)>& run)
{
    return WithGameEntry(host, owner, project, scene, recipe, run, true);
}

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
    return WithGameEntry(host, owner, project, scene, nullptr,
                         [&](GameEntry& entry) { return RunGameGraphics(host, platform, entry, std::move(desc)); });
}

Status detail::RunActivityEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                                std::string_view scene, GraphicsApplicationPlatform& platform,
                                renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe) noexcept
{
    return RunActivityEntry(host, owner, project, scene, platform, std::move(desc), recipe, {});
}

Status detail::RunActivityEntry(engine::EngineHost& host, module::ModuleId owner, std::string_view project,
                                std::string_view scene, GraphicsApplicationPlatform& platform,
                                renderer::RendererOpenDesc desc, const scene::SceneRecipe* recipe,
                                const input::MappingBundle& mappings) noexcept
{
    MobileInputSession input;
    if (const auto started = input.Start(host, mappings); !started)
    {
        return started;
    }
    if (auto* const observer = GetMobileObservation())
    {
        for (const auto& mapping : mappings.InitialMappings)
        {
            std::string id;
            for (const auto byte : mapping.Id.Bytes)
            {
                id += std::format("{:02x}", byte);
            }
            observer->Record(std::format("mapping context={} inputs={} id={} priority={}", input.Game().Context(),
                                         static_cast<const void*>(&input.System()), id, mapping.Priority));
        }
    }
    const auto result = WithGameEntry(
        host, owner, project, scene, recipe,
        [&](GameEntry& entry)
        {
            platform.BindMobileInput(&input);
            const auto frames = RunGameGraphics(host, platform, entry, std::move(desc));
            platform.BindMobileInput(nullptr);
            input.BeginStop();
            return frames;
        },
        true);
    input.FinishStop();
    return result;
}
#endif
} // namespace pg::app
