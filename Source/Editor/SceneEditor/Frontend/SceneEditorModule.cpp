#include "SceneEditorModule.h"

#include <ApplicationModule.h>
#include <EcsModule.h>
#include <ModuleDescriptor.h>
#include <RendererModule.h>
#include <WorldRenderScene.h>
#include <array>

namespace pg::editor
{
const module::ModuleDefinition* QuerySceneEditorModule() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
        module::ModuleDependency{.Id = app::kApplicationModuleId, .Version = {.Major = 1}},
        module::ModuleDependency{.Id = renderer::kRendererModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kSceneEditorModuleId,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "Scene Editor",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept
        { return app::WorldRenderScene::Declare(registration, kSceneEditorRenderBridge); },
    };
    return &kDefinition;
}
} // namespace pg::editor
