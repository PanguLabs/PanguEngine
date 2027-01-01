#include "OriginGameModule.h"
#include "Actions.h"
#include "Door.h"
#include "RetainedScene.h"
#include <PanguPlatform.h>

#include <ActionSet.h>
#include <ApplicationModule.h>
#include <DocumentSceneFrame.h>
#include <EcsModule.h>
#include <Error.h>
#include <GameEntry.h>
#include <InputAction.h>
#include <InputModule.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <RendererTypes.h>
#include <SceneWorldPreparation.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <print>
#include <string_view>
#include <system_error>
#include <utility>

#if PG_PLATFORM_ANDROID
#include <sys/system_properties.h>
#endif

namespace pg::project::OriginGame
{
namespace
{
using app::LinearColor;
using app::TriangleVertex;
constexpr renderer::IndexedQuad kFixtureQuad{
    .Vertices = std::to_array<TriangleVertex>({
        {.X = -0.75F, .Y = -0.75F, .Color = {.A = 1.0F}},
        {.X = 0.75F, .Y = -0.75F, .Color = {.R = 1.0F, .A = 1.0F}},
        {.X = 0.75F, .Y = 0.75F, .Color = {.A = 1.0F}},
        {.X = -0.75F, .Y = 0.75F, .Color = {.G = 1.0F, .A = 1.0F}},
    }),
    .Indices = {0, 1, 2, 0, 2, 3},
};

constexpr LinearColor kBackground{.A = 1.0F};
constexpr LinearColor kRed{.R = 1.0F, .A = 1.0F};
constexpr LinearColor kGreen{.G = 1.0F, .A = 1.0F};
constexpr LinearColor kBlue{.B = 1.0F, .A = 1.0F};
constexpr auto kInitial = std::to_array<TriangleVertex>({
    {.X = -0.875F, .Y = -0.5F, .Color = kRed},
    {.X = -0.125F, .Y = -0.5F, .Color = kGreen},
    {.X = -0.5F, .Y = 0.5F, .Color = kBlue},
});
constexpr auto kUpdated = []
{
    auto triangle = kInitial;
    for (auto& vertex : triangle)
    {
        vertex.X += 1.0F;
    }
    triangle.at(0).Color = kBlue;
    triangle.at(1).Color = kRed;
    triangle.at(2).Color = kGreen;
    return triangle;
}();

enum class Scene : std::uint8_t
{
    kClear,
    kTriangle,
    kIndexedMesh,
    kMeshTransform,
    kDocument,
};

bool HasSignal(const char* name) noexcept
{
    std::error_code error;
    return std::filesystem::exists(name, error);
}

class Game final
{
public:
    [[nodiscard]] Status Start([[maybe_unused]] std::string_view project, std::string_view scene) noexcept
    {
        if (scene == "retained-scene")
        {
            Retained.emplace();
            return {};
        }
        Observing = HasSignal("observe-scenes");
        if (scene == "clear")
        {
            Selected = Scene::kClear;
            Label = "first-frame";
        }
        else if (scene == "triangle")
        {
            Selected = Scene::kTriangle;
            Label = "first-triangle";
        }
        else if (scene == "indexed-mesh")
        {
            Selected = Scene::kIndexedMesh;
        }
        else if (scene == "/Game/Scenes/origin.scene")
        {
            Selected = Scene::kDocument;
            Label = "origin-scene";
        }
        else if (!scene.empty() && scene != "mesh-transform")
        {
            std::println(stderr, "Unknown OriginGame scene {}", scene);
            return std::unexpected(Error{ErrorDomainId::Constant<0x70672e67616d65ULL>(), 1});
        }
        return {};
    }
    [[nodiscard]] bool UsesWorld() const noexcept { return Retained.has_value() || Selected == Scene::kDocument; }
    [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle world) noexcept
    {
        if (Retained)
        {
            return Retained->BindWorld(host, world);
        }
        if (Selected == Scene::kDocument)
        {
            const auto access = ecs::AcquireWorld(host, world);
            if (!access)
            {
                return std::unexpected(access.error());
            }
            const auto bridge = app::WorldRenderScene::Acquire(host, world, kModuleId, kBridgeDeclaration);
            if (!bridge)
            {
                return std::unexpected(bridge.error());
            }
            WorldAccess = *access;
            BridgeAccess = *bridge;
            Host = &host;
        }
        return {};
    }
    void Stop() noexcept
    {
        Retained.reset();
        DocumentScene = {};
        DocumentFrame = {};
        WorldAccess = {};
        BridgeAccess = {};
        Host = nullptr;
    }
    [[nodiscard]] const renderer::IndexedQuad* GetQuad() const noexcept
    {
        if (Retained)
        {
            return RetainedScene::GetQuad();
        }
        return Selected == Scene::kIndexedMesh || Selected == Scene::kMeshTransform ? &kFixtureQuad : nullptr;
    }
    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (Retained)
        {
            return Retained->Frame(graphics);
        }
        const bool requestReopen = Observing && HasSignal("reopen");
        bool reopen = requestReopen && !Reopened && GetQuad() != nullptr;
        if (reopen)
        {
            if (auto ready = graphics.ReopenGraphics(); !ready)
            {
                return std::unexpected(ready.error());
            }
            Reopened = true;
        }
        const auto frame = Selected == Scene::kDocument ? DrawDocument(graphics, requestReopen)
                                                              .transform(
                                                                  [&](const app::DocumentFrameResult& drawn)
                                                                  {
                                                                      reopen = drawn.Reopened;
                                                                      return drawn.Frame;
                                                                  })
                                                        : Draw(graphics);
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (!Observing)
        {
            return app::LoopControl::kContinue;
        }
        if (*frame == app::FrameResult::kPresentRequested)
        {
            ++Requests;
            if (reopen)
            {
                std::println("{} reopened", Label);
            }
            std::println("{} present-request-progress={}", Label, Requests);
            std::fflush(stdout);
        }
        else
        {
            ++Skipped;
        }
        if (Requests >= 120 && HasSignal("stop"))
        {
            std::println("{} present-requests={} skipped={} failures=0", Label, Requests, Skipped);
            return app::LoopControl::kStop;
        }
        return app::LoopControl::kContinue;
    }

private:
    [[nodiscard]] bool UseUpdatedTriangle() const noexcept
    {
#if PG_PLATFORM_ANDROID
        // 真机观察器在同一 Activity 的窗口恢复前切换三角形。
        std::array<char, PROP_VALUE_MAX> phase{};
        __system_property_get("debug.pangu.origin_triangle", phase.data());
        return std::string_view{phase.data()} == "updated";
#else
        return Observing && HasSignal("second-triangle");
#endif
    }
    [[nodiscard]] Result<app::FrameResult> Draw(app::GraphicsContext& graphics) noexcept
    {
        constexpr LinearColor kSky{.R = 0.05F, .G = 0.32F, .B = 0.58F, .A = 1.0F};
        switch (Selected)
        {
        case Scene::kClear:
            return graphics.Present(Observing && HasSignal("second-color") ? kRed : kSky);
        case Scene::kTriangle:
            return graphics.PresentTriangle(kBackground, UseUpdatedTriangle() ? kUpdated : kInitial);
        case Scene::kIndexedMesh:
            return graphics.PresentIndexedMesh(kBackground);
        case Scene::kMeshTransform:
            return graphics.PresentIndexedMesh(kBackground, Transform());
        case Scene::kDocument:
            break;
        }
        std::unreachable();
    }
    [[nodiscard]] Result<app::DocumentFrameResult> DrawDocument(app::GraphicsContext& graphics, bool reopen) noexcept
    {
        const auto world = WorldAccess.TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        const auto bridge = BridgeAccess.TryBorrow();
        if (!bridge)
        {
            return std::unexpected(bridge.error());
        }
        if (DocumentScene == renderer::SceneId{})
        {
            const auto scene = graphics.CreateScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            if (const auto bound = (*bridge)->Bind(*Host, *scene); !bound)
            {
                return std::unexpected(bound.error());
            }
            DocumentScene = *scene;
        }
        return DocumentFrame.Draw(graphics, **bridge, **world, DocumentScene, reopen);
    }
    [[nodiscard]] renderer::MeshTransform Transform() const noexcept
    {
        if (!Observing)
        {
            const auto elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - Epoch).count();
            return Translation(0.5F * std::sin(elapsed));
        }
        if (Reopened)
        {
            return {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        }
        if (HasSignal("right"))
        {
            return Translation(0.5F);
        }
        if (HasSignal("left"))
        {
            return Translation(-0.5F);
        }
        if (HasSignal("perspective"))
        {
            return {.Elements = {1, 0, 0, 0.5F, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        }
        if (HasSignal("rotate"))
        {
            return {.Elements = {0, 0.5F, 0, 0, -0.25F, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        }
        return {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    }
    [[nodiscard]] static renderer::MeshTransform Translation(float x) noexcept
    {
        return {.Elements = {0.4F, 0, 0, 0, 0, 0.4F, 0, 0, 0, 0, 1, 0, x, 0, 0, 1}};
    }
    std::optional<RetainedScene> Retained;
    const engine::EngineHost* Host{};
    module::ScopeAccess<ecs::World> WorldAccess;
    module::ScopeAccess<app::WorldRenderScene> BridgeAccess;
    renderer::SceneId DocumentScene;
    app::DocumentSceneFrame DocumentFrame;
    Scene Selected{Scene::kMeshTransform};
    std::string_view Label{"indexed-mesh"};
    std::chrono::steady_clock::time_point Epoch{std::chrono::steady_clock::now()};
    unsigned Requests{};
    unsigned Skipped{};
    bool Observing{};
    bool Reopened{};
};
constexpr std::array kDependencies{
    module::ModuleDependency{.Id = app::kApplicationModuleId, .Version = {.Major = 1}},
    module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    module::ModuleDependency{.Id = input::kInputModuleId, .Version = {.Major = 1}},
};
constexpr module::DeclarationId kGameplayDeclaration{
    .Bytes =
        {
            std::byte{0x87},
            std::byte{0x85},
            std::byte{0x20},
            std::byte{0xef},
            std::byte{0x67},
            std::byte{0x78},
            std::byte{0x45},
            std::byte{0x5a},
            std::byte{0x8d},
            std::byte{0x84},
            std::byte{0xc4},
            std::byte{0x76},
            std::byte{0x60},
            std::byte{0x93},
            std::byte{0xf7},
            std::byte{0xae},
        },
};
} // namespace

const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kModuleId,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "OriginGame",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> Status
        {
            const std::array actions{input::Describe(kInteract)};
            if (const auto actionSet = input::DeclareActionSet(registration, kGameplayDeclaration, actions); !actionSet)
            {
                return actionSet;
            }
            if (const auto preparation =
                    scene::DeclareSceneWorldPreparation(registration, {.Prepare = PrepareDoorWorld});
                !preparation)
            {
                return preparation;
            }
            if (const auto bridge = app::WorldRenderScene::Declare(registration, kBridgeDeclaration); !bridge)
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
                                     }},
                {}, "Game entry");
        },
    };
    return &kDefinition;
}
} // namespace pg::project::OriginGame
