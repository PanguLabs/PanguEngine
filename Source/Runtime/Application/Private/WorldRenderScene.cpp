#include "SceneResourceBinding.h"
#include <WorldRenderScene.h>

#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetRecipeEnvelope.h>
#include <Error.h>
#include <FailureContext.h>
#include <HostServiceAccess.h>
#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <RegistrationContext.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeFactory.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <flecs.h>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <set>
#include <utility>
#include <variant>
#include <vector>

namespace pg::app
{
namespace
{
[[nodiscard]] auto InvalidBinding() noexcept
{
    return std::unexpected(
        renderer::MakeRendererError(renderer::RendererStage::kScene, renderer::RendererError::kInvalidState));
}

void ReportFailure(Status& outcome, renderer::SceneId scene, std::uint64_t entity, const renderer::InstanceDesc& value,
                   Error error) noexcept
{
    std::println(stderr,
                 "WorldRenderScene entity={} target-scene={}:{} mesh(scene={}:{}, key={}:{}) "
                 "material(scene={}:{}, key={}:{}) domain={:x} code={}",
                 entity, scene.Key.Index, scene.Key.Generation, value.Mesh.Scene.Key.Index,
                 value.Mesh.Scene.Key.Generation, value.Mesh.Key.Index, value.Mesh.Key.Generation,
                 value.Material.Scene.Key.Index, value.Material.Scene.Key.Generation, value.Material.Key.Index,
                 value.Material.Key.Generation, error.Domain().Value(), error.Code());
    if (outcome)
    {
        outcome = std::unexpected(error);
    }
}
} // namespace

WorldRenderScene::WorldRenderScene(module::ScopeHandle scope) noexcept
    : Scope(scope)
    , Resources(std::make_unique<detail::SceneResourceBinding>())
{
}

WorldRenderScene::~WorldRenderScene() = default;

Status WorldRenderScene::Declare(module::RegistrationContext& registration, module::DeclarationId declaration) noexcept
{
    constexpr std::array kDependencies{
        module::ScopeDependency{.Id = ecs::kEcsWorldDeclaration, .Scope = service::Scope::kWorld},
    };
    return registration.DeclareFactory(
        declaration, service::Scope::kWorld,
        module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                             {
                                 const auto world = context.Dependency<ecs::World>(ecs::kEcsWorldDeclaration);
                                 if (!world)
                                 {
                                     return std::unexpected(world.error());
                                 }
                                 (*world)->Native().component<WorldMeshInstance>();
                                 (*world)->Native().component<scene::SceneRenderable>();
                                 const auto owned = context.Own(
                                     std::unique_ptr<WorldRenderScene>{new WorldRenderScene(context.Scope())},
                                     module::ScopeHooks<WorldRenderScene>{
                                         .RequestStop =
                                             [](WorldRenderScene& bridge) noexcept
                                         {
                                             bridge.Stopping = true;
                                             bridge.Resources->Assets().Unregister();
                                         },
                                         .PollStopped = [](WorldRenderScene& bridge, FailureContext&) noexcept -> Status
                                         {
                                             if (bridge.Scene == renderer::SceneId{})
                                             {
                                                 return {};
                                             }
                                             const auto session = bridge.SessionAccess.TryBorrow();
                                             return session ? bridge.Detach(**session)
                                                            : Status{std::unexpected(session.error())};
                                         },
                                     });
                                 return owned ? Status{} : std::unexpected(owned.error());
                             }},
        kDependencies, "World render scene");
}

Result<module::ScopeAccess<WorldRenderScene>> WorldRenderScene::Acquire(const engine::EngineHost& host,
                                                                        module::ScopeHandle world,
                                                                        module::ModuleId owner,
                                                                        module::DeclarationId declaration) noexcept
{
    return engine::detail::HostResourceAccess::Acquire<WorldRenderScene>(
        host, {.Scope = world, .Owner = owner, .Declaration = declaration, .Kind = service::Scope::kWorld});
}

Status WorldRenderScene::Bind(const engine::EngineHost& host, renderer::SceneId scene) noexcept
{
    if (Stopping || Scene != renderer::SceneId{})
    {
        return InvalidBinding();
    }
    const auto world = ecs::AcquireWorld(host, Scope);
    if (!world)
    {
        return std::unexpected(world.error());
    }
    const auto session = renderer::AcquireRenderer(host);
    if (!session)
    {
        return std::unexpected(session.error());
    }
    const auto borrowed = session->TryBorrow();
    if (!borrowed)
    {
        return std::unexpected(borrowed.error());
    }
    if (const auto ready = (*borrowed)->SetSceneSyncComplete(scene, false); !ready)
    {
        return ready;
    }
    if (const auto assets = Resources->Assets().Bind(host, *world); !assets)
    {
        return assets;
    }
    Scene = scene;
    WorldAccess = *world;
    SessionAccess = *session;
    return {};
}

Status WorldRenderScene::Sync(ecs::World& world, renderer::RendererSession& session) noexcept
{
    return SyncImpl(world, session, nullptr);
}

Status WorldRenderScene::RetryAsset(const asset::LoadReport& failure) noexcept
{
    if (Stopping || Scene == renderer::SceneId{})
    {
        return InvalidBinding();
    }
    return Resources->Assets().RetryAsset(failure);
}

Status WorldRenderScene::SyncWithDiagnostics(ecs::World& world, renderer::RendererSession& session,
                                             std::optional<SceneResourceFailure>& resourceFailure,
                                             bool preview) noexcept
{
    resourceFailure.reset();
    return SyncImpl(world, session, &resourceFailure, preview);
}

Status WorldRenderScene::SyncImpl(ecs::World& world, renderer::RendererSession& session,
                                  std::optional<SceneResourceFailure>* resourceFailure, bool preview) noexcept
{
    const auto boundWorld = WorldAccess.TryBorrow();
    const auto boundSession = SessionAccess.TryBorrow();
    if (Stopping || !boundWorld || boundWorld->Get() != &world || !boundSession || boundSession->Get() != &session)
    {
        return InvalidBinding();
    }
    if (const auto ready = session.SetSceneSyncComplete(Scene, false); !ready)
    {
        return ready;
    }

    if (const auto ready = Resources->Assets().BeginSync(); !ready)
    {
        return ready;
    }

    std::map<std::uint64_t, std::variant<renderer::InstanceDesc, const scene::SceneRenderable*>> desired;
    const auto& native = world.Native();
    native.each<const WorldMeshInstance>(
        [&](flecs::entity entity, const WorldMeshInstance& mesh)
        {
            // 单组件遍历包括停用行和不参与查询的表，保持原查询的可见性语义。
            if (entity.enabled() && !entity.has(EcsNotQueryable) && entity.enabled<WorldMeshInstance>())
            {
                desired.try_emplace(entity.id(), mesh.Value);
            }
        });
    native.each<const scene::SceneRenderable>(
        [&](flecs::entity entity, const scene::SceneRenderable& renderable)
        {
            if (entity.enabled() && !entity.has(EcsNotQueryable) && entity.enabled<scene::SceneRenderable>())
            {
                desired.insert_or_assign(entity.id(), &renderable);
            }
        });

    Status outcome;
    for (auto it = Instances.begin(); it != Instances.end();)
    {
        if (desired.contains(it->first))
        {
            ++it;
            continue;
        }
        const auto removed = session.RemoveInstance(Scene, it->second.Id);
        if (!removed)
        {
            ReportFailure(outcome, Scene, it->first, it->second.Value, removed.error());
            ++it;
            continue;
        }
        Resources->Assets().Commit(it->first, false);
        it = Instances.erase(it);
    }
    std::optional<SceneResourceFailure> fallback;
    std::set<asset::ProductId> substitutions;
    for (const auto& [entity, source] : desired)
    {
        bool typed = false;
        renderer::InstanceDesc value;
        if (const auto* manual = std::get_if<renderer::InstanceDesc>(&source))
        {
            value = *manual;
        }
        else
        {
            const auto& renderable = *std::get<const scene::SceneRenderable*>(source);
            typed = renderable.Mesh.Product.has_value();
            Resources->Assets().Select(entity, preview);
            auto* diagnostic = resourceFailure != nullptr && !*resourceFailure ? resourceFailure : nullptr;
            const auto resolved =
                world.Scenes()
                    .WorldTransform(native.entity(entity))
                    .and_then([&](const auto& transform)
                              { return Resources->Resolve(session, Scene, renderable, transform, diagnostic); });
            // 已替代的诊断不能占用后续阻断失败的重试凭证。
            if (diagnostic != nullptr && *diagnostic && (resolved || (*diagnostic)->Cause != resolved.error()))
            {
                if (resolved && !preview && (*diagnostic)->Report)
                {
                    substitutions.insert((*diagnostic)->Report->Id);
                }
                if (resolved && !fallback)
                {
                    fallback = std::move(*diagnostic);
                }
                diagnostic->reset();
            }
            if (!resolved)
            {
                const auto error = resolved.error();
                if (!typed)
                {
                    std::println(stderr, "WorldRenderScene entity={} mesh={} material={} domain={:x} code={}", entity,
                                 renderable.Mesh.Value, renderable.Material.Value, error.Domain().Value(),
                                 error.Code());
                }
                else if (const auto* report = Resources->Assets().TakeNewFailure())
                {
                    std::println(stderr,
                                 "WorldRenderScene origin={} manager={} domain={} batch={} product={}:{} "
                                 "generation={} revision={} attempt={} stage={} member={} expected={} actual={} "
                                 "cause={:x}:{}",
                                 report->Requested.Origin, Resources->Assets().ManagerInstance(), report->Domain,
                                 report->Batch, deployment::recipe::IdText(report->Id.Asset.Bytes), report->Id.SubId,
                                 report->Generation, report->Revision, report->Attempt,
                                 static_cast<unsigned>(report->Stage), report->Member, report->ExpectedKind,
                                 report->ActualKind, error.Domain().Value(), error.Code());
                }
                if (outcome || outcome.error() == renderer::MakeRendererError(renderer::RendererStage::kScene,
                                                                              renderer::RendererError::kBusy))
                {
                    outcome = std::unexpected(error);
                }
                continue;
            }
            value = *resolved;
        }
        const auto existing = Instances.find(entity);
        if (existing == Instances.end())
        {
            if (const auto added = session.AddInstance(Scene, value))
            {
                Instances.try_emplace(entity, Instance{.Id = *added, .Value = value});
            }
            else
            {
                ReportFailure(outcome, Scene, entity, value, added.error());
                continue;
            }
        }
        else if (existing->second.Value != value)
        {
            if (const auto updated = session.UpdateInstance(Scene, existing->second.Id, value); updated)
            {
                existing->second.Value = value;
            }
            else
            {
                ReportFailure(outcome, Scene, entity, value, updated.error());
                continue;
            }
        }
        Resources->Assets().Commit(entity, typed);
    }
    std::set<renderer::MeshId> meshes;
    std::set<renderer::MaterialId> materials;
    for (const auto& entry : Instances)
    {
        meshes.insert(entry.second.Value.Mesh);
        materials.insert(entry.second.Value.Material);
    }
    const auto retired = Resources->Assets().Sweep(session, Scene, meshes, materials);
    const auto swept = Resources->Sweep(session, Scene, meshes, materials);
    if (outcome && !retired)
    {
        return retired;
    }
    if (outcome && !swept)
    {
        return swept;
    }
    if (outcome && resourceFailure != nullptr && fallback)
    {
        fallback->Substitutions.assign(substitutions.begin(), substitutions.end());
        *resourceFailure = std::move(fallback);
    }
    if (!outcome && preview && !Instances.empty())
    {
        // 预览可继续提交已成功绑定的实例。错误仍交给调用方，Busy 会在下一帧继续推进。
        if (auto drawable = session.SetSceneSyncComplete(Scene, true); !drawable)
        {
            return drawable;
        }
    }
    return outcome ? session.SetSceneSyncComplete(Scene, true) : outcome;
}

Status WorldRenderScene::Detach(renderer::RendererSession& session) noexcept
{
    if (Scene == renderer::SceneId{})
    {
        return {};
    }
    const auto boundSession = SessionAccess.TryBorrow();
    if (!boundSession || boundSession->Get() != &session)
    {
        return InvalidBinding();
    }
    std::vector<renderer::InstanceId> owned;
    owned.reserve(Instances.size());
    for (const auto& entry : Instances)
    {
        owned.push_back(entry.second.Id);
    }
    if (const auto retired = session.RetireSceneInstances(Scene, owned); !retired)
    {
        return retired;
    }
    Instances.clear();
    if (const auto detached = Resources->Assets().Detach(session, Scene); !detached)
    {
        return detached;
    }
    if (const auto swept = Resources->Sweep(session, Scene, {}, {}); !swept)
    {
        return swept;
    }
    Scene = {};
    WorldAccess = {};
    SessionAccess = {};
    return {};
}
} // namespace pg::app
