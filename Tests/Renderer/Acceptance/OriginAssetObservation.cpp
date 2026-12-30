#include "OriginAssetObservation.h"
#include "Deployment/Entry.h"
#include "DesktopGame.h"
#include "GameEntryAccess.h"
#include "MobileObservation.h"
#include "ProjectSelection.h"
#include "StageStartup.h"

#include <AssetHandle.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <EngineHost.h>
#include <Error.h>
#include <GameEntry.h>
#include <HostAssets.h>
#include <InputAssets.h>
#include <InputEvent.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <PanguApplication.h>
#include <PanguPlatform.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#if PG_PLATFORM_WINDOWS
#include <process.h>
#else
#include <unistd.h>
#endif

namespace pg::project
{
namespace
{
constexpr Error kInvalid{ErrorDomainId::Constant<0x70672e6f726967ULL>(), 1};
constexpr std::string_view kScene = "/Game/Scenes/origin.scene";
constexpr double kStep = 0.25;
constexpr std::size_t kSteps = 12;

bool Signal(const std::string& name)
{
    std::error_code error;
    return std::filesystem::is_regular_file(name, error);
}

// 复用 GameEntry 在 Recipe 发布和真实模拟步完成后的观察点。
class Trajectory final : public app::detail::MobileObservation
{
public:
    void Loaded(ecs::World& /*world*/, std::span<const scene::InstanceBinding> published) noexcept override
    {
        for (const auto& binding : published)
        {
            if (binding.Placement.empty())
            {
                Root = binding.Instance;
            }
        }
    }

    void Advanced(ecs::World& world, double deltaSeconds) noexcept override
    {
        if (deltaSeconds != kStep)
        {
            return;
        }
        const auto& graph = world.Scenes();
        const auto door = graph.Find(Root, {.Placements = {}, .Node = {.Low = 0x1003}});
        const auto left = graph.Find(Root, {.Placements = {}, .Node = {.Low = 0x1002}});
        if (!door || !left)
        {
            return;
        }
        const auto pose = graph.WorldTransform(*door);
        const auto fixed = graph.WorldTransform(*left);
        if (pose && fixed && std::abs(fixed->Elements.at(12) + 0.45) < 1e-12)
        {
            std::println("origin step={} x={:.6f}", ++Steps, pose->Elements.at(12));
        }
    }

    void Stopping() noexcept override {}
    void Record(std::string_view /*event*/) noexcept override {}
    void Context(const void* /*system*/, std::uint64_t /*id*/) noexcept override {}
    void Tick(std::int64_t /*nanoseconds*/, bool /*reset*/) noexcept override {}
    void Presented(std::uint64_t /*nativeGeneration*/, renderer::SurfaceId /*surface*/) noexcept override {}
    [[nodiscard]] std::size_t Count() const noexcept { return Steps; }

private:
    scene::SceneInstanceId Root{};
    std::size_t Steps{};
};

[[nodiscard]] Status Replay(const engine::EngineHost& host, app::GameEntry& game, const input::MappingBundle& mappings,
                            bool pad)
{
    input::InputSystem system;
    auto session = input::OpenSession(host, system, mappings.Mappings, mappings.InitialMappings);
    if (!session || !system.SetFocus(session->Context()))
    {
        return std::unexpected(kInvalid);
    }
    const auto send = [&](input::EventPayload payload)
    {
        return system.Submit(
            {.Timestamp = {}, .DeviceId = pad ? 2U : 1U, .WindowId = {}, .Payload = std::move(payload)},
            session->Context());
    };
    if (pad && !send(input::DeviceConnectedEvent{
                   .Sample = {.Kind = input::DeviceKind::kGamepad, .Name = "Pad", .Controls = {}},
               }))
    {
        return std::unexpected(kInvalid);
    }
    for (std::size_t index = 0; index < kSteps; ++index)
    {
        if (index < 8 && index % 3 != 2)
        {
            const bool down = index % 3 == 0;
            const auto submitted =
                pad ? send(input::GamepadButtonEvent{
                          .Button = input::GamepadButton::kFaceSouth,
                          .Down = down,
                      })
                    : send(input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = down});
            if (!submitted)
            {
                return submitted;
            }
        }
        if (game.AdvanceInput(kStep, system, session->Context(), {}) != true)
        {
            return std::unexpected(kInvalid);
        }
    }
    return {};
}

// 第一场景由 OriginGame 创建。第二个 World 同样使用项目的桥接声明和已发布的场景 Recipe。
// 两次同色观测之间确实呈现白帧，避免重开或拒绝后重复采到旧图。
class SecondScene final
{
public:
    explicit SecondScene(module::ModuleId owner)
        : Owner(owner)
    {
    }
    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}
    [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle world) noexcept
    {
        constexpr module::DeclarationId kBridge{.Bytes = {std::byte{0xa6}, std::byte{0x70}, std::byte{0x68}}};
        auto access = ecs::AcquireWorld(host, world);
        auto bridge = app::WorldRenderScene::Acquire(host, world, Owner, kBridge);
        if (!access || !bridge)
        {
            return std::unexpected(kInvalid);
        }
        Host = &host;
        World = *access;
        Bridge = *bridge;
        return {};
    }

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        const auto world = World.TryBorrow();
        const auto bridge = Bridge.TryBorrow();
        if (!world || !bridge)
        {
            return std::unexpected(kInvalid);
        }
        if (Scene == renderer::SceneId{})
        {
            const auto scene = graphics.CreateScene();
            if (!scene || !(*bridge)->Bind(*Host, *scene))
            {
                return std::unexpected(kInvalid);
            }
            Scene = *scene;
        }
        if (const auto sync = graphics.SyncWorldScene(**bridge, **world); !sync)
        {
            if (sync.error() ==
                renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kBusy))
            {
                return app::LoopControl::kContinue;
            }
            return std::unexpected(sync.error());
        }
        const auto frame = graphics.Present({.R = 1, .G = 1, .B = 1, .A = 1});
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (*frame == app::FrameResult::kPresentRequested)
        {
            std::println("origin barrier={}", ++Frames);
            std::fflush(stdout);
        }
        return app::LoopControl::kContinue;
    }

private:
    module::ModuleId Owner;
    const engine::EngineHost* Host{};
    module::ScopeAccess<ecs::World> World;
    module::ScopeAccess<app::WorldRenderScene> Bridge;
    renderer::SceneId Scene;
    std::uint64_t Frames{};
};

struct Observation
{
    engine::EngineHost* Host;
    StageSession* Stage;
    const ProjectSelection* Selection;
    app::GameEntry Barrier;
    std::size_t Phase{};
    bool Waiting{};

    [[nodiscard]] Status Refresh(std::string_view label, asset::UpdateReason reason, bool reject = false) const
    {
        std::string diagnostic;
        if (!Selection->Deployment)
        {
            return std::unexpected(kInvalid);
        }
        auto view = OpenStageView(std::filesystem::path(label), *Selection->Deployment, deployment::Layout::kDesktop,
                                  diagnostic);
        if (!view || view->Entry.Root == Stage->View->Entry.Root)
        {
            std::println(stderr, "Invalid refresh {} {}", label, diagnostic);
            return std::unexpected(kInvalid);
        }
        const auto root = view->Entry.Root;
        const auto changed = Stage->Refresh(std::move(*view), reason);
        std::println("origin refresh={} root={} accepted={}", label, root, changed.has_value());
        if (changed.has_value() == reject || (changed && Stage->View->Entry.Root != root))
        {
            return std::unexpected(kInvalid);
        }
        return {};
    }

    [[nodiscard]] Status Advance(app::GameEntry& game)
    {
        switch (Phase)
        {
        case 1:
            if (const auto moved = Replay(*Host, game, Stage->Loaded.Mappings, false); !moved)
            {
                return moved;
            }
            if (!Stage->Loaded.Recipe)
            {
                return std::unexpected(kInvalid);
            }
            return Barrier.StartWorld(*Host, Selection->Owner, &*Stage->Loaded.Recipe);
        case 2:
            return Refresh("B", asset::UpdateReason::kRefresh);
        case 3:
            return Refresh("Bad", asset::UpdateReason::kRefresh, true);
        case 4:
            // 由 OriginGame 处理 reopen 信号。
            return {};
        case 5:
            return Refresh("Repack", asset::UpdateReason::kMigration);
        case 6:
            return Refresh("A", asset::UpdateReason::kRollback);
        default:
            return std::unexpected(kInvalid);
        }
    }

    [[nodiscard]] Status Record(std::string_view phase) const
    {
        const auto* tile = Stage->Assets->Source().FindKey("/Game/Textures/tile.png");
        const auto access = renderer::AcquireRenderer(*Host);
        if (tile == nullptr || !access)
        {
            return std::unexpected(kInvalid);
        }
        const auto& manager = Stage->Assets->Manager();
        const auto handle = asset::AssetRef<app::TextureAsset>(tile->Id).Get(manager);
        const auto renderer = access->TryBorrow();
        if (!handle || !renderer)
        {
            return std::unexpected(kInvalid);
        }
        const auto revision = handle->Revision();
        if (!revision)
        {
            return std::unexpected(revision.error());
        }
        std::println("origin state={} revision={} reads={} device={}", phase, *revision,
                     manager.Inspect().PhysicalReads, (*renderer)->OverlayDeviceGeneration());
        std::fflush(stdout);
        return {};
    }
};

Observation*& Current()
{
    static thread_local Observation* slot{};
    return slot;
}
} // namespace

Result<app::GameEntry*> OriginDrawEntry(app::GameEntry& game)
{
    auto* const active = Current();
    if (active == nullptr)
    {
        return &game;
    }
    constexpr std::array kPhases{"initial", "moved", "updated", "rejected", "reopened", "repacked", "rollback"};
    auto& observation = *active;
    auto& phase = observation.Phase;
    if (!observation.Waiting && phase + 1 < kPhases.size() && Signal(std::format("advance-{}", kPhases.at(phase + 1))))
    {
        if (const auto state = observation.Record(kPhases.at(phase)); !state)
        {
            return std::unexpected(state.error());
        }
        ++phase;
        if (const auto advanced = observation.Advance(game); !advanced)
        {
            return std::unexpected(advanced.error());
        }
        std::println("origin phase={}", kPhases.at(phase));
        observation.Waiting = true;
    }
    if (observation.Waiting)
    {
        if (!Signal(std::format("draw-{}", kPhases.at(phase))))
        {
            return &observation.Barrier;
        }
        observation.Waiting = false;
    }
    return &game;
}

Status FinishOriginObservation()
{
    auto* const active = Current();
    if (active == nullptr)
    {
        return {};
    }
    const auto state = active->Phase == 6 ? active->Record("rollback") : Status{std::unexpected(kInvalid)};
    const auto closed = active->Barrier.FinishWorld();
    active->Barrier.Stop();
    return closed ? state : closed;
}

Status ObserveOriginGame(engine::EngineHost& host, const ProjectSelection& selection, StageSession& startup,
                         std::string_view scene, renderer::RendererOpenDesc desc)
{
#if PG_PLATFORM_WINDOWS
    const auto pid = _getpid();
#else
    const auto pid = getpid();
#endif
    std::println("origin pid={}", pid);
    std::println("origin scene=[{}] target={} mode={} root={}", scene, startup.View->Entry.Identity.Target,
                 PG_ORIGIN_MODE, startup.View->Entry.Root);
    const auto& loaded = startup.Loaded;
    if ((scene == kScene) != loaded.Recipe.has_value() || loaded.Mappings.InitialMappings.size() != 1 ||
        scene != startup.SelectedScene)
    {
        return std::unexpected(kInvalid);
    }
    std::println("origin active priority={}", loaded.Mappings.InitialMappings.front().Priority);
    const auto stats = startup.Assets->Manager().Inspect();
    std::println("origin startup reads={} decodes={} handles={}", stats.PhysicalReads, stats.Decodes, stats.External);
    const auto* recipe = loaded.Recipe ? &*loaded.Recipe : nullptr;
    if (recipe != nullptr)
    {
        for (const bool pad : {false, true})
        {
            Trajectory trace;
            app::detail::BindMobileObservation(&trace);
            const auto played = app::detail::RunWithEntry(host, selection.Owner, selection.Name, scene, recipe,
                                                          [&](app::GameEntry& entry)
                                                          { return Replay(host, entry, loaded.Mappings, pad); });
            app::detail::BindMobileObservation(nullptr);
            if (!played || trace.Count() != kSteps)
            {
                return std::unexpected(kInvalid);
            }
            std::println("origin trajectory {} steps={}", pad ? "FaceSouth" : "E", trace.Count());
        }
    }
    if (!Signal("observe-scenes"))
    {
        return recipe != nullptr ? Status{}
                                 : app::detail::RunWithEntry(host, selection.Owner, selection.Name, scene, nullptr,
                                                             [](app::GameEntry&) -> Status { return {}; });
    }
    Observation observation{
        .Host = &host,
        .Stage = &startup,
        .Selection = &selection,
        .Barrier = app::GameEntry(std::make_unique<SecondScene>(selection.Owner)),
    };
    Current() = recipe != nullptr ? &observation : nullptr;
    std::println("origin phase=initial");
    app::detail::DesktopGame desktop(selection.Window);
    const auto result =
        desktop.Run(host, selection.Owner, selection.Name, scene, std::move(desc), recipe, loaded.Mappings);
    Current() = nullptr;
    if (result)
    {
        std::println("origin renderer drained");
    }
    return result;
}
} // namespace pg::project
