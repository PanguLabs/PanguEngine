#pragma once
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <Result.h>
#include <SceneResourceSource.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace pg::asset
{
class AssetManager;
}

namespace pg::renderer
{
class RendererSession;
}
namespace pg::app::detail
{
class HostAssetAccess;
class RenderAssetBinding;

[[nodiscard]] renderer::MeshInput Input(const MeshAsset& mesh, renderer::InputPin pin);
[[nodiscard]] renderer::TextureInput Input(const TextureAsset& texture, renderer::InputPin pin);
[[nodiscard]] renderer::SceneSource<renderer::MeshInput> MeshSource(std::weak_ptr<HostAssetAccess> access,
                                                                    asset::ProductId id);
[[nodiscard]] renderer::SceneSource<renderer::TextureInput> TextureSource(std::weak_ptr<HostAssetAccess> access,
                                                                          asset::ProductId id);

// 每次可见集发生变化时重新登记，只有绑定本身持有强引用。票据不会阻止 World 退出。
struct VisibleScene
{
    std::reference_wrapper<RenderAssetBinding> Binding;
    std::reference_wrapper<renderer::RendererSession> Session;
    renderer::SceneId Scene;
};

class RenderAssetUpdates final : public asset::GroupParticipant
{
public:
    explicit RenderAssetUpdates(asset::AssetSource& catalog)
        : Catalog(catalog)
    {
    }
    void Register(RenderAssetBinding& binding, renderer::RendererSession& session, renderer::SceneId scene);
    void Remove(const std::shared_ptr<VisibleScene>& visible);
    void UseConservativeUpdates() noexcept { Conservative = true; }
    [[nodiscard]] bool GroupsSoftMapping(const asset::ProductInfo& parent,
                                         const asset::AssetDependency& edge) const noexcept override;
    [[nodiscard]] Result<std::shared_ptr<const ShaderPipelineBinding>>
    BindPipeline(asset::AssetManager& manager, std::span<const asset::ProductId> stages,
                 std::uint64_t availableBindings);
    [[nodiscard]] Status Restore(asset::ProductId id, const MaterialAsset& material);
    [[nodiscard]] bool NeedsSoftTarget(const asset::ProductInfo& parent,
                                       const asset::AssetDependency& edge) const noexcept override;
    [[nodiscard]] Result<std::unique_ptr<asset::GroupChange>>
    PrepareGroup(asset::UpdateReason reason, const asset::AssetSource& source,
                 std::span<const asset::GroupItem> items) noexcept override;

private:
    class Change;
    using Scenes = std::map<renderer::SceneId, std::weak_ptr<VisibleScene>>;
    using Index = std::map<asset::ProductId, Scenes>;
    Index Active;
    bool Conservative{};
    std::vector<std::weak_ptr<ShaderPipelineBinding>> Pipelines;
    // 同一管理器只存在一份提案。准备成功后登记，提交或撤销均解除。
    std::map<std::pair<renderer::SceneId, asset::ProductId>, renderer::TextureId> Reserved;
    std::uint64_t VisibilityRevision{};
    asset::AssetSource& Catalog;
};
} // namespace pg::app::detail
