#pragma once

#include <ModuleIdentity.h>
#include <PanguECSExport.h>
#include <Result.h>
#include <SceneGraph.h>
#include <ScopeIdentity.h>
#include <vector>

namespace pg::ecs
{
class World;
}
namespace pg::engine
{
class EngineHost;
}
namespace pg::module
{
class RegistrationContext;
}

namespace pg::scene
{
struct SceneWorldPreparation
{
    // World 开放后调用一次，登记适配器并准备此 World 的项目状态。
    Status (*Prepare)(ecs::World& world) noexcept {};
    // 初次加载及每次预览刷新均传入当前组合。每个放置最多一组，目标须在当前 World 发布。
    Status (*Bind)(ecs::World& world, const SceneRecipe& recipe,
                   std::vector<SceneExternalBindings>& externals) noexcept {};
};

[[nodiscard]] PG_ECS_API Status DeclareSceneWorldPreparation(module::RegistrationContext& registration,
                                                             SceneWorldPreparation preparation);

// World 必须已开放借用。项目未登记准备器时直接成功。
[[nodiscard]] PG_ECS_API Status PrepareSceneWorld(const engine::EngineHost& host, module::ModuleId owner,
                                                  module::ScopeHandle scope) noexcept;

[[nodiscard]] PG_ECS_API Result<std::vector<SceneExternalBindings>>
ResolveSceneBindings(const engine::EngineHost& host, module::ModuleId owner, module::ScopeHandle scope,
                     const SceneRecipe& recipe) noexcept;
} // namespace pg::scene
