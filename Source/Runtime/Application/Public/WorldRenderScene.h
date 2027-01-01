#pragma once

#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <Error.h>
#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <PanguApplicationExport.h>
#include <RenderScene.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pg::engine
{
class EngineHost;
}

namespace pg::ecs
{
class World;
}

namespace pg::module
{
class RegistrationContext;
}

namespace pg::renderer
{
class RendererSession;
}

namespace pg::app
{
namespace detail
{
class SceneResourceBinding;
}

// Application 的 World 工厂先登记组件。跨模块消费方在所属 World 显式绑定后使用强类型 API。
struct WorldMeshInstance
{
    renderer::InstanceDesc Value;
};

enum class SceneResourceKind : std::uint8_t
{
    kMesh,
    kTexture,
    kMaterial,
};

struct SceneResourceFailure
{
    SceneResourceKind Kind{};
    std::string Key;
    Error Cause;
    // 管理器凭证为弱引用。保留原始入口与依赖链，不延长资产或装配寿命。
    std::optional<asset::LoadReport> Report = std::nullopt;
    // 非预览模式下仅允许替代可选纹理。诊断保留首个错误及本次成功同步实际替代的所有原产品。
    std::vector<asset::ProductId> Substitutions;
};

// 一个 World/场景绑定。同步和退休均在 Renderer 会话线程执行。
class PG_APPLICATION_API WorldRenderScene final
{
public:
    WorldRenderScene(const WorldRenderScene&) = delete;
    WorldRenderScene& operator=(const WorldRenderScene&) = delete;
    WorldRenderScene(WorldRenderScene&&) = delete;
    WorldRenderScene& operator=(WorldRenderScene&&) = delete;
    ~WorldRenderScene();

    [[nodiscard]] static Status Declare(module::RegistrationContext& registration,
                                        module::DeclarationId declaration) noexcept;
    [[nodiscard]] static Result<module::ScopeAccess<WorldRenderScene>>
    Acquire(const engine::EngineHost& host, module::ScopeHandle world, module::ModuleId owner,
            module::DeclarationId declaration) noexcept;

    // 每个场景应只绑定一个桥接。访问令牌不延长资源生命周期。
    [[nodiscard]] Status Bind(const engine::EngineHost& host, renderer::SceneId scene) noexcept;
    [[nodiscard]] Status Sync(ecs::World& world, renderer::RendererSession& session) noexcept;
    // 每次同步清空上次诊断，优先保留首个阻断失败。同步成功时可返回首个已替代资源的原始错误。
    [[nodiscard]] Status SyncWithDiagnostics(ecs::World& world, renderer::RendererSession& session,
                                             std::optional<SceneResourceFailure>& resourceFailure,
                                             bool preview = false) noexcept;
    // 仅宿主安全点。仅当前仍需该成员且失败尝试相同时，显式重试同一来源的读取。
    [[nodiscard]] Status RetryAsset(const asset::LoadReport& failure) noexcept;
    [[nodiscard]] Status Detach(renderer::RendererSession& session) noexcept;

private:
    explicit WorldRenderScene(module::ScopeHandle scope) noexcept;
    [[nodiscard]] Status SyncImpl(ecs::World& world, renderer::RendererSession& session,
                                  std::optional<SceneResourceFailure>* resourceFailure, bool preview = false) noexcept;

    struct Instance
    {
        renderer::InstanceId Id;
        renderer::InstanceDesc Value;
    };

    module::ScopeHandle Scope;
    renderer::SceneId Scene;
    module::ScopeAccess<ecs::World> WorldAccess;
    module::ScopeAccess<renderer::RendererSession> SessionAccess;
    std::map<std::uint64_t, Instance> Instances;
    std::unique_ptr<detail::SceneResourceBinding> Resources;
    bool Stopping{};
};
} // namespace pg::app
