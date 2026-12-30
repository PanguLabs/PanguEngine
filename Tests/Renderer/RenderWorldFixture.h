#pragma once

#include "FakeFrameBackend.h"
#include "RendererDeclaration.h"
#include <DocumentSceneFrame.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <PanguApplication.h>
#include <RegistrationContext.h>
#include <RenderScene.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldRenderScene.h>
#include <array>
#include <cstddef>
#include <expected>
#include <gtest/gtest.h>
#include <memory>
#include <string_view>
#include <utility>

namespace pg::renderer::test
{
using app::WorldRenderScene;
using detail::FakeFrameBackend;
using detail::RendererSessionTestAccess;

inline constexpr module::ModuleId kBridgeOwner{.Bytes = {std::byte{0xf7}, std::byte{0x27}}};
inline constexpr module::DeclarationId kBridgeDeclaration{.Bytes = {std::byte{0xf7}, std::byte{0x28}}};

inline const module::ModuleDefinition* QueryTestBridge() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kBridgeOwner,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "Bridge",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept
        { return WorldRenderScene::Declare(registration, kBridgeDeclaration); },
    };
    return &kDefinition;
}

inline const module::ModuleDefinition* QueryTestRenderer() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = renderer::kRendererModuleId,
                .Version = {.Major = 1},
                .Dependencies = {},
                .DisplayName = "Fake renderer",
                .BuildIdentity = {},
            },
        .RegisterModule =
            [](module::RegistrationContext& registration) noexcept
        {
            return registration.DeclareFactory(
                renderer::detail::kRendererSessionDeclaration, service::Scope::kHost,
                module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                                     {
                                         auto backend = std::make_unique<FakeFrameBackend>();
                                         backend->Controls().MeshLayout = {
                                             .IndexCount = 3,
                                             .VertexCount = 3,
                                             .Ranges = {{.IndexCount = 3}},
                                         };
                                         // RendererSession 不可移动，须在分配时直接构造。
                                         // NOLINTNEXTLINE(modernize-make-unique)
                                         auto session = std::unique_ptr<RendererSession>{
                                             new RendererSession(RendererSessionTestAccess::Make(std::move(backend)))};
                                         const auto owned = context.Own(std::move(session));
                                         return owned ? Status{} : std::unexpected(owned.error());
                                     }});
        },
    };
    return &kDefinition;
}

struct View
{
    module::ScopeHandle Scope;
    module::ScopeBorrow<ecs::World> World;
    module::ScopeBorrow<WorldRenderScene> Bridge;
    renderer::SceneId Scene;
};

inline void CreateView(engine::EngineHost& host, engine::HostOperationReport& report, RendererSession& session,
                       View& view)
{
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    view.Scope = *scope;
    const auto world = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(world);
    auto borrowed = world->TryBorrow();
    ASSERT_TRUE(borrowed);
    view.World = std::move(*borrowed);
    view.World->Native().component<scene::SceneRenderable>();
    view.World->Native().component<scene::SceneSpatial>();
    const auto bridge = WorldRenderScene::Acquire(host, *scope, kBridgeOwner, kBridgeDeclaration);
    ASSERT_TRUE(bridge);
    auto bound = bridge->TryBorrow();
    ASSERT_TRUE(bound);
    view.Bridge = std::move(*bound);
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    view.Scene = *scene;
    ASSERT_TRUE(view.Bridge->Bind(host, *scene));
}

class DocumentGame final
{
public:
    explicit DocumentGame(View& view) noexcept
        : Target(&view)
    {
    }
    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}
    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        return Document.Draw(graphics, *Target->Bridge, *Target->World, Target->Scene, false)
            .transform([](const auto&) { return app::LoopControl::kContinue; });
    }

private:
    View* Target;
    app::DocumentSceneFrame Document;
};
} // namespace pg::renderer::test
