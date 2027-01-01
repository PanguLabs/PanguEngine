#pragma once

#include "HostAssetAccess.h"
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <Error.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <Result.h>
#include <ScopeAccess.h>
#include <WorldRenderScene.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>

namespace pg::scene
{
struct AffineTransform;
struct SceneRenderable;
} // namespace pg::scene

namespace pg::app::detail
{
struct VisibleScene;
// 每个 World 只绑定一处场景。相同产品在该场景内共享槽，实体各自保留持有。
class RenderAssetBinding final
{
public:
    RenderAssetBinding() = default;
    ~RenderAssetBinding();
    RenderAssetBinding(const RenderAssetBinding&) = delete;
    RenderAssetBinding& operator=(const RenderAssetBinding&) = delete;
    RenderAssetBinding(RenderAssetBinding&&) = delete;
    RenderAssetBinding& operator=(RenderAssetBinding&&) = delete;
    [[nodiscard]] Status Bind(const engine::EngineHost& host, const module::ScopeAccess<ecs::World>& world);
    void Unregister() noexcept;
    [[nodiscard]] Status RetryAsset(const asset::LoadReport& failure) noexcept;
    [[nodiscard]] static Status RetryVisible(HostAssetAccess& access, const asset::LoadReport& failure,
                                             const RenderAssetBinding* required = nullptr);
    [[nodiscard]] const asset::LoadReport* TakeNewFailure() noexcept;
    [[nodiscard]] std::uint64_t ManagerInstance() const noexcept;
    [[nodiscard]] Status BeginSync();
    void Select(std::uint64_t entity, bool preview) noexcept
    {
        Current = entity;
        Preview = preview;
    }
    [[nodiscard]] Result<renderer::InstanceDesc> Resolve(renderer::RendererSession& session, renderer::SceneId scene,
                                                         const scene::SceneRenderable& renderable,
                                                         const scene::AffineTransform& transform,
                                                         std::optional<SceneResourceFailure>* failure) noexcept;
    void Commit(std::uint64_t entity, bool typed);
    [[nodiscard]] Status Sweep(renderer::RendererSession& session, renderer::SceneId scene,
                               const std::set<renderer::MeshId>& meshes,
                               const std::set<renderer::MaterialId>& materials) noexcept;
    [[nodiscard]] Status Detach(renderer::RendererSession& session, renderer::SceneId scene) noexcept;

private:
    friend class RenderAssetUpdates;
    std::shared_ptr<VisibleScene> Visible;
    bool VisibilityChanged{};
    struct Lease
    {
        asset::ProductId MeshId;
        asset::ProductId MaterialId;
        asset::AssetHandle<MeshAsset> Mesh;
        asset::AssetHandle<MaterialAsset> Material;
        asset::AssetHandle<TextureAsset> SoftTexture;
        bool DefaultMesh{};
        bool DefaultMaterial{};
    };
    struct RequestState
    {
        // 同一 Client 和入口的多个实体可共享一次显式恢复。最后一个等待者退出才撤销。
        std::shared_ptr<asset::AssetLoadHandle> Request;
        std::size_t Count{};
        std::optional<asset::LoadReport> Failure;
        // 同一管理器内 Attempt 唯一。仅对尚未领取结果的这次请求有效。
        std::set<std::uint64_t> ApprovedRetries;
        bool Reported{};
    };
    struct Candidate
    {
        Lease Held;
        // 预览替代与作者目标独立，不能用于下一次原件请求。
        std::optional<Lease> Placeholder;
        // Soft 请求与父材质分组独立，领取前须确认仍是发起请求时的目标。
        std::optional<asset::ProductId> SoftTarget;
        // Game 整批请求。预览单独推进网格，避免材质的 Soft 目标被缺失网格阻塞。
        RequestState Resources;
        RequestState Geometry;
        [[nodiscard]] const std::optional<asset::LoadReport>& Failure() const noexcept
        {
            return Geometry.Failure ? Geometry.Failure : Resources.Failure;
        }
        bool Seen{};
    };
    struct MaterialSlot
    {
        renderer::MaterialId Id;
        renderer::TextureId Texture;
        std::optional<asset::ProductId> FallbackFor;
    };

    [[nodiscard]] static Status Claim(Candidate& pending, RequestState& state, std::uint64_t entity);
    [[nodiscard]] bool UsePlaceholder(const HostAssetAccess& access, Candidate& pending, const Lease* previous,
                                      std::optional<asset::ProductId>& substitute) const;
    [[nodiscard]] bool StillVisible(std::uint64_t entity, const Lease& held) const;
    [[nodiscard]] Status Load(asset::AssetManager& manager, Candidate& pending);
    enum class Role : std::uint8_t
    {
        kPair,
        kMesh,
        kMaterial,
    };
    [[nodiscard]] Status LoadRole(asset::AssetManager& manager, Candidate& pending, RequestState& state, Role role);
    [[nodiscard]] Result<renderer::MaterialId> PrepareMaterial(renderer::RendererSession& session,
                                                               renderer::SceneId scene, Lease& held,
                                                               std::optional<asset::ProductId> substitute);
    std::weak_ptr<HostAssetAccess> Access;
    module::ScopeAccess<ecs::World> World;
    std::optional<asset::ClientId> Client;
    std::uint64_t Current{};
    bool Preview{};
    std::map<std::uint64_t, Lease> Active;
    std::map<std::uint64_t, Candidate> Pending;
    std::map<asset::ProductId, renderer::MeshId> Meshes;
    std::map<asset::ProductId, renderer::TextureId> Textures;
    std::map<asset::ProductId, MaterialSlot> Materials;
    // 一次同步中，同材质的后续实体不能绕过前一次设备准备失败。
    std::map<asset::ProductId, Error> RestoreFailures;
};
} // namespace pg::app::detail
