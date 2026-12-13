#include "DockingProject.h"
#include "DockingSnapshot.h"
#include "OriginGameModule.h"

#include <ApplicationModule.h>
#include <EcsError.h>
#include <EcsModule.h>
#include <FailureContext.h>
#include <GameEntry.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleError.h>
#include <RegistrationContext.h>
#include <SceneGraph.h>
#include <SceneWorldPreparation.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>
#include <array>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::OriginGame
{
namespace
{
constexpr module::DeclarationId kBridge{.Bytes = {std::byte{0x81}}};
constexpr module::DeclarationId kStopProbe{.Bytes = {std::byte{0x82}}};
constexpr module::DeclarationId kHostStopProbe{.Bytes = {std::byte{0x83}}};

struct HostStopProbe
{
    module::ScopeAdmission Admission;
};

struct StopProbe
{
    module::ScopeAdmission HostAdmission;
    unsigned BusyPolls{};
    bool WaitForHost{};
};

[[nodiscard]] Status BuildHostStopProbe(module::ScopeBuildContext& context) noexcept
{
    auto probe = std::make_unique<HostStopProbe>();
    auto* const staged = probe.get();
    const auto owned = context.Own(std::move(probe));
    if (!owned)
    {
        return std::unexpected(owned.error());
    }
    staged->Admission = owned->Admission();
    return {};
}

[[nodiscard]] Status BuildStopProbe(module::ScopeBuildContext& context) noexcept
{
    const auto probe = context.Dependency<HostStopProbe>(kHostStopProbe);
    if (!probe)
    {
        return std::unexpected(probe.error());
    }
    constexpr unsigned kBusyPolls = 2;
    std::error_code error;
    const unsigned polls = std::filesystem::exists("BusyStop", error) ? kBusyPolls : 0;
    const bool waitForHost = std::filesystem::exists("BusyUntilHostShutdown", error);
    const auto owned =
        context.Own(std::make_unique<StopProbe>(StopProbe{
                        .HostAdmission = (*probe)->Admission, .BusyPolls = polls, .WaitForHost = waitForHost}),
                    {.RequestStop = [](StopProbe&) noexcept {},
                     .PollStopped = [](StopProbe& value, FailureContext&) noexcept -> Status
                     {
                         if (value.WaitForHost)
                         {
                             if (value.HostAdmission.IsAccepting())
                             {
                                 return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
                             }
                             std::puts("Docking Host finished World retirement");
                             return {};
                         }
                         if (value.BusyPolls == 0)
                         {
                             return {};
                         }
                         --value.BusyPolls;
                         std::puts("Docking World retirement busy");
                         return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
                     }});
    return owned ? Status{} : std::unexpected(owned.error());
}

[[nodiscard]] auto InvalidFixture() noexcept
{
    return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
}

class Game final
{
public:
    [[nodiscard]] Status Start(std::string_view /*project*/, std::string_view key) noexcept
    {
        Legacy = key == "legacy.scene.json";
        if (Legacy)
        {
            std::puts("Docking received the legacy scene selection");
            return {};
        }
        return key == "Scenes/dock.scene.json" ? Status{} : InvalidFixture();
    }

    // 显式 recipe 即请求创建 World，夹具关闭旧的按需创建条件。
    [[nodiscard]] bool UsesWorld() const noexcept { return false; }

    [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle scope) noexcept
    {
        const auto access = ecs::AcquireWorld(host, scope);
        const auto bridge = app::WorldRenderScene::Acquire(host, scope, kModuleId, kBridge);
        if (!access || !bridge)
        {
            return std::unexpected(access ? bridge.error() : access.error());
        }
        const auto world = access->TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        scene::test::BindDockingComponents(**world);
        WorldAccess = *access;
        // 此夹具与宿主静态链接，订阅回调的代码在整个进程期间有效。
        auto listener =
            (*world)->Scenes().Subscribe(scene::SceneListener{[this](const scene::SceneChange& change) noexcept
                                                              {
                                                                  if (change.Kind == scene::SceneChangeKind::kAdded)
                                                                  {
                                                                      Captured = Capture(change.Instance).has_value();
                                                                  }
                                                              }});
        if (!listener)
        {
            return std::unexpected(listener.error());
        }
        Hook = std::move(*listener);
        BridgeAccess = *bridge;
        Host = &host;
        return {};
    }

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (Legacy)
        {
            return app::LoopControl::kStop;
        }
        const auto world = WorldAccess.TryBorrow();
        const auto bridge = BridgeAccess.TryBorrow();
        if (!world || !bridge || Host == nullptr || !Captured)
        {
            std::fputs("Docking game did not load its cooked World\n", stderr);
            return InvalidFixture();
        }
        if (Scene == renderer::SceneId{})
        {
            const auto created = graphics.CreateScene();
            if (!created)
            {
                return std::unexpected(created.error());
            }
            Scene = *created;
            if (const auto bound = (*bridge)->Bind(*Host, Scene); !bound)
            {
                return std::unexpected(bound.error());
            }
        }
        const auto synced = graphics.SyncWorldScene(**bridge, **world);
        if (!synced)
        {
            return std::unexpected(synced.error());
        }
        const auto frame = graphics.PresentScene(Scene, {}, {});
        if (!frame || *frame != app::FrameResult::kPresentRequested)
        {
            return frame ? Result<app::LoopControl>{app::LoopControl::kContinue} : std::unexpected(frame.error());
        }
        std::puts("Docking Game presented");
        return app::LoopControl::kStop;
    }

    void Stop() noexcept { Hook.reset(); }

private:
    [[nodiscard]] Status Capture(scene::SceneInstanceId instance) noexcept
    {
        const auto world = WorldAccess.TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        auto& graph = (*world)->Scenes();
        const auto snapshot =
            scene::test::ReadDockingSnapshot(**world, [&](const auto& key) { return graph.Find(instance, key); });
        if (!snapshot)
        {
            return InvalidFixture();
        }
        std::ofstream output{"Docking.snapshot", std::ios::binary};
        output << *snapshot;
        output.close();
        return output ? Status{} : InvalidFixture();
    }

    const engine::EngineHost* Host{};
    module::ScopeAccess<ecs::World> WorldAccess;
    module::ScopeAccess<app::WorldRenderScene> BridgeAccess;
    std::optional<scene::Subscription> Hook;
    renderer::SceneId Scene;
    bool Captured{};
    bool Legacy{};
};
} // namespace

const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = app::kApplicationModuleId, .Version = {.Major = 1}},
        module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor = {.Id = kModuleId,
                       .Version = {.Major = 1},
                       .Dependencies = kDependencies,
                       .DisplayName = "Docking Game fixture",
                       .BuildIdentity = {}},
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> Status
        {
            if (const auto prepare = scene::DeclareSceneWorldPreparation(
                    registration, {.Prepare = scene::test::PrepareDocking, .Bind = scene::test::BindDocking});
                !prepare)
            {
                return prepare;
            }
            if (const auto owner = registration.DeclareFactory(kHostStopProbe, service::Scope::kHost,
                                                               module::ScopeFactory{BuildHostStopProbe});
                !owner)
            {
                return owner;
            }
            const std::array stopDependencies{module::ScopeDependency{.Id = kHostStopProbe}};
            if (const auto probe = registration.DeclareFactory(kStopProbe, service::Scope::kWorld,
                                                               module::ScopeFactory{BuildStopProbe}, stopDependencies);
                !probe)
            {
                return probe;
            }
            if (const auto bridge = app::WorldRenderScene::Declare(registration, kBridge); !bridge)
            {
                return bridge;
            }
            return registration.DeclareFactory(
                app::kGameEntryDeclaration, service::Scope::kHost,
                module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                                     {
                                         const auto owned =
                                             context.Own(std::make_unique<app::GameEntry>(std::make_unique<Game>()));
                                         return owned ? Status{} : std::unexpected(owned.error());
                                     }});
        },
    };
    return &kDefinition;
}
} // namespace pg::project::OriginGame
