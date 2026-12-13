#include <SceneWorldPreparation.h>

#include "SceneBindingGroups.h"

#include <EcsError.h>
#include <HostServiceAccess.h>
#include <ModuleDeclaration.h>
#include <ModuleError.h>
#include <ModuleIdentity.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <cstddef>
#include <expected>
#include <memory>
#include <vector>

namespace pg::scene
{
namespace
{
constexpr module::DeclarationId kPreparation{
    .Bytes =
        {
            std::byte{0x62},
            std::byte{0xd8},
            std::byte{0x6c},
            std::byte{0xaa},
            std::byte{0x68},
            std::byte{0x4b},
            std::byte{0x41},
            std::byte{0xf9},
            std::byte{0x8e},
            std::byte{0x70},
            std::byte{0x8f},
            std::byte{0x7e},
            std::byte{0xeb},
            std::byte{0xb2},
            std::byte{0xee},
            std::byte{0x32},
        },
};

Status WithPreparation(const engine::EngineHost& host, module::ModuleId owner, module::ScopeHandle scope,
                       const auto& invoke) noexcept
{
    if (!owner.IsValid())
    {
        return {};
    }
    const auto access = engine::detail::HostResourceAccess::Acquire<SceneWorldPreparation>(
        host, {.Scope = scope, .Owner = owner, .Declaration = kPreparation, .Kind = service::Scope::kWorld});
    if (!access)
    {
        if (access.error() == module::MakeModuleError(module::ModuleError::kNotFound))
        {
            return {};
        }
        return std::unexpected(access.error());
    }
    const auto preparation = access->TryBorrow();
    if (!preparation)
    {
        return std::unexpected(preparation.error());
    }
    const auto worldAccess = ecs::AcquireWorld(host, scope);
    if (!worldAccess)
    {
        return std::unexpected(worldAccess.error());
    }
    const auto world = worldAccess->TryBorrow();
    return world ? invoke(**preparation, **world) : std::unexpected(world.error());
}
} // namespace

Status DeclareSceneWorldPreparation(module::RegistrationContext& registration, SceneWorldPreparation preparation)
{
    return registration.DeclareFactory(
        kPreparation, service::Scope::kWorld,
        module::ScopeFactory{[preparation](module::ScopeBuildContext& context) noexcept -> Status
                             {
                                 const auto owned = context.Own(std::make_unique<SceneWorldPreparation>(preparation));
                                 return owned ? Status{} : std::unexpected(owned.error());
                             }});
}

Status PrepareSceneWorld(const engine::EngineHost& host, module::ModuleId owner, module::ScopeHandle scope) noexcept
{
    return WithPreparation(host, owner, scope, [](const SceneWorldPreparation& preparation, ecs::World& world) noexcept
                           { return preparation.Prepare != nullptr ? preparation.Prepare(world) : Status{}; });
}

Result<std::vector<SceneExternalBindings>> ResolveSceneBindings(const engine::EngineHost& host, module::ModuleId owner,
                                                                module::ScopeHandle scope,
                                                                const SceneRecipe& recipe) noexcept
{
    std::vector<SceneExternalBindings> bindings;
    const auto resolved =
        WithPreparation(host, owner, scope, [&](const SceneWorldPreparation& preparation, ecs::World& world) noexcept
                        { return preparation.Bind != nullptr ? preparation.Bind(world, recipe, bindings) : Status{}; });
    if (!resolved)
    {
        return std::unexpected(resolved.error());
    }
    if (!detail::IndexExternalBindingGroups(recipe.Instances, bindings))
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    for (const auto& instance : bindings)
    {
        for (const auto& binding : instance.Bindings)
        {
            if (binding.Instance.World != scope)
            {
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
            }
        }
    }
    return bindings;
}
} // namespace pg::scene
