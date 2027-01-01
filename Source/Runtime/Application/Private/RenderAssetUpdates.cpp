#include "RenderAssetUpdates.h"
#include "HostAssetAccess.h"
#include "RenderAssetBinding.h"
#include "RenderDefaults.h"

#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <AssetUpdate.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <Result.h>
#include <SceneResourceSource.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace pg::app::detail
{
namespace
{
using asset::ProductId;
using Items = std::map<ProductId, const asset::GroupItem*>;
using Interfaces = std::map<ProductId, const ShaderInterface*>;

[[nodiscard]] auto Stale() { return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidHandle)); }

// 重验以管线为单位。未改动阶段的需求在首次绑定或上次提交时已核对，布局在绑定期内不变。
[[nodiscard]] Status CheckInterfaces(ShaderPipelineBinding& pipeline, const Interfaces& changes)
{
    ++pipeline.InterfaceChecks;
    for (const auto& [id, shader] : changes)
    {
        if (pipeline.Stages.contains(id) && (shader->RequiredBindings & ~pipeline.AvailableBindings) != 0)
        {
            return std::unexpected(asset::MakeAssetError(asset::AssetError::kTypeMismatch));
        }
    }
    return {};
}

// 内建解码器统一输出单层 RGBA8 sRGB。校验尺寸与实际字节，兼容 DDS 和 KTX 容器。
[[nodiscard]] bool Compatible(const TextureAsset& texture)
{
    return texture.Width != 0 && texture.Height != 0 && texture.Pixels().size() % 4U == 0 &&
           std::uint64_t{texture.Width} * texture.Height == texture.Pixels().size() / 4U;
}

struct ScenePlan
{
    std::vector<renderer::MeshChange> Meshes;
    std::vector<renderer::TextureChange> Textures;
    std::vector<renderer::MaterialChange> Materials;
    std::vector<renderer::TextureId> Retire;
    std::map<ProductId, std::size_t> Indices;
    std::map<ProductId, ProductId> Targets;
    std::map<ProductId, const TextureAsset*> Bound;
    std::vector<asset::AssetBorrow<TextureAsset>> Borrowed;
};
} // namespace

Result<std::shared_ptr<const ShaderPipelineBinding>> RenderAssetUpdates::BindPipeline(asset::AssetManager& manager,
                                                                                      std::span<const ProductId> stages,
                                                                                      std::uint64_t availableBindings)
{
    if (stages.empty())
    {
        return Stale();
    }
    auto pipeline = std::make_shared<ShaderPipelineBinding>();
    pipeline->AvailableBindings = availableBindings;
    Interfaces interfaces;
    std::vector<asset::AssetBorrow<ShaderInterface>> borrowed;
    for (const auto id : stages)
    {
        if (pipeline->Stages.contains(id))
        {
            continue;
        }
        auto handle = asset::AssetRef<ShaderInterface>(id).LoadSynchronous(manager);
        if (!handle)
        {
            return std::unexpected(handle.error());
        }
        auto shader = handle->Borrow();
        if (!shader)
        {
            return std::unexpected(shader.error());
        }
        pipeline->Stages.emplace(id, std::move(*handle));
        interfaces.emplace(id, shader->Get());
        borrowed.push_back(std::move(*shader));
    }
    if (auto status = CheckInterfaces(*pipeline, interfaces); !status)
    {
        return std::unexpected(status.error());
    }
    std::erase_if(Pipelines, [](const auto& pipeline) { return pipeline.expired(); });
    Pipelines.push_back(pipeline);
    return pipeline;
}

void RenderAssetUpdates::Remove(const std::shared_ptr<VisibleScene>& visible)
{
    if (visible)
    {
        ++VisibilityRevision;
        for (auto it = Active.begin(); it != Active.end();)
        {
            it->second.erase(visible->Scene);
            if (it->second.empty())
            {
                it = Active.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
}

void RenderAssetUpdates::Register(RenderAssetBinding& binding, renderer::RendererSession& session,
                                  renderer::SceneId scene)
{
    Remove(binding.Visible);
    binding.Visible.reset();
    if (binding.Active.empty())
    {
        return;
    }
    binding.Visible = std::make_shared<VisibleScene>(binding, session, scene);
    ++VisibilityRevision;
    const auto add = [&](const auto& slots)
    {
        for (const auto& [id, _] : slots)
        {
            Active[id].emplace(scene, binding.Visible);
        }
    };
    add(binding.Meshes);
    add(binding.Materials);
    add(binding.Textures);
}

bool RenderAssetUpdates::GroupsSoftMapping(const asset::ProductInfo& parent,
                                           const asset::AssetDependency& edge) const noexcept
{
    return Conservative && parent.Kind == "Material" && edge.Kind == "Texture";
}

bool RenderAssetUpdates::NeedsSoftTarget(const asset::ProductInfo& parent,
                                         const asset::AssetDependency& edge) const noexcept
{
    return parent.Kind == "Material" && edge.Kind == "Texture" && Active.contains(parent.Id);
}

class RenderAssetUpdates::Change final : public asset::GroupChange
{
public:
    Change(RenderAssetUpdates& owner, asset::AssetSource source)
        : Owner(owner)
        , Catalog(std::move(source))
        , VisibilityRevision(owner.VisibilityRevision)
    {
    }

    [[nodiscard]] Status Prepare(std::span<const asset::GroupItem> items)
    {
        Items members;
        Scenes visible;
        Interfaces shaders;
        for (const auto& item : items)
        {
            if (item.Candidate != nullptr)
            {
                if (const auto* shader = item.Candidate->Get<ShaderInterface>())
                {
                    shaders.emplace(item.Id, shader);
                    UpdatedShaders.insert(item.Id);
                }
                if (const auto* texture = item.Candidate->Get<TextureAsset>())
                {
                    if (!Compatible(*texture))
                    {
                        return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidSource));
                    }
                    if (item.Change != nullptr)
                    {
                        item.Change->Details.Width = texture->Width;
                        item.Change->Details.Height = texture->Height;
                        const auto* prior = item.Previous != nullptr ? item.Previous->Get<TextureAsset>() : nullptr;
                        if (prior == nullptr || prior->Width != texture->Width || prior->Height != texture->Height)
                        {
                            item.Change->Add(asset::ChangeFlag::kLayout);
                        }
                    }
                }
            }
            members.emplace(item.Id, &item);
            if (!item.ContentChanged && item.Candidate == nullptr)
            {
                const auto* product = Catalog.FindProduct(item.Id);
                if (product != nullptr && product->Kind == "Texture")
                {
                    Migrations.insert(item.Id);
                }
            }
            auto& expected = Expected[item.Id];
            if (const auto found = Owner.Active.find(item.Id); found != Owner.Active.end())
            {
                if (Owner.Conservative && item.ContentChanged &&
                    std::ranges::any_of(found->second,
                                        [&](const auto& row)
                                        {
                                            const auto scene = row.second.lock();
                                            return scene && scene->Binding.get().Meshes.contains(item.Id);
                                        }))
                {
                    return std::unexpected(asset::MakeAssetError(asset::AssetError::kBusy));
                }
                expected = found->second;
                visible.insert(expected.begin(), expected.end());
            }
        }
        if (!shaders.empty())
        {
            for (const auto& weak : Owner.Pipelines)
            {
                if (const auto pipeline = weak.lock(); pipeline && Affected(*pipeline))
                {
                    if (auto status = CheckInterfaces(*pipeline, shaders); !status)
                    {
                        return status;
                    }
                    CheckedPipelines.insert(weak);
                }
            }
        }
        for (const auto& [_, weak] : visible)
        {
            const auto scene = weak.lock();
            if (!scene)
            {
                return Stale();
            }
            if (auto status = PrepareScene(scene, members); !status)
            {
                return status;
            }
        }
        for (const auto& change : Changes)
        {
            for (const auto& [id, texture] : change.Added)
            {
                Owner.Reserved.emplace(std::pair{texture.Scene, id}, texture);
            }
        }
        return {};
    }

    // 原件已由管理器接纳。沿用场景更新的准备和复核，所有共享该材质的可见实例一起换回。
    [[nodiscard]] Status Restore(ProductId id, const MaterialAsset& material)
    {
        const auto scenes = Owner.Active.find(id);
        if (scenes == Owner.Active.end())
        {
            return Stale();
        }
        for (const auto& [_, weak] : scenes->second)
        {
            const auto scene = weak.lock();
            if (!scene)
            {
                return Stale();
            }
            auto& binding = scene->Binding.get();
            if (binding.Materials.at(id).FallbackFor != material.BaseColor.GetProductId())
            {
                continue;
            }
            auto& change = Changes.emplace_back();
            change.Scene = scene;
            ScenePlan plan;
            if (auto status = PrepareMaterial(binding, id, material, plan, change, nullptr, {}); !status)
            {
                return status;
            }
            if (auto status = PrepareSlots(scene, {}, plan, change); !status)
            {
                return status;
            }
        }
        if (auto status = Validate(); !status)
        {
            return status;
        }
        Commit();
        return {};
    }

    [[nodiscard]] Status Validate() const noexcept override
    {
        // 准备后绑定的新管线只验证过旧接口，不能随该票据切换。
        if (!UpdatedShaders.empty())
        {
            for (const auto& weak : Owner.Pipelines)
            {
                if (const auto pipeline = weak.lock();
                    pipeline && Affected(*pipeline) && !CheckedPipelines.contains(weak))
                {
                    return Stale();
                }
            }
        }
        // 包括准备时没有可见消费者的产品。相同场景新增同产品的实例也会替换弱登记。
        for (const auto& [id, expected] : Expected)
        {
            // 此间没有 World 改变登记时，增减的槽只可能来自同一提案中已先提交的材质组。
            // 新槽已带按产品重开的回调，已退出的槽也不再需要迁移。
            if (VisibilityRevision == Owner.VisibilityRevision && Migrations.contains(id))
            {
                continue;
            }
            const auto found = Owner.Active.find(id);
            if (found == Owner.Active.end() ? !expected.empty()
                                            : !std::ranges::equal(expected, found->second,
                                                                  [](const auto& left, const auto& right)
                                                                  {
                                                                      return left.first == right.first &&
                                                                             !left.second.expired() &&
                                                                             left.second.lock() == right.second.lock();
                                                                  }))
            {
                return Stale();
            }
        }
        for (const auto& change : Changes)
        {
            const auto visible = change.Scene.lock();
            if (!visible)
            {
                return Stale();
            }
            const auto& textures = visible->Binding.get().Textures;
            if (change.Migration && !textures.contains(*change.Migration))
            {
                continue;
            }
            // 同一产品只能发布一次。借用前组预留的候选须确认所属组已成功提交。
            if (std::ranges::any_of(change.Added, [&](const auto& item) { return textures.contains(item.first); }))
            {
                return Stale();
            }
            for (const auto& [id, texture] : change.Shared)
            {
                if (!textures.contains(id) || textures.at(id) != texture)
                {
                    return Stale();
                }
            }
            if (auto ready = change.Device->Validate(); !ready)
            {
                return ready;
            }
            for (const auto& [_, lease] : change.Leases)
            {
                if (lease.Handle && lease.Handle.Revision() != lease.Revision)
                {
                    return Stale();
                }
            }
        }
        return {};
    }

    void Commit() noexcept override
    {
        ReleaseReservations();
        for (auto& change : Changes)
        {
            const auto visible = change.Scene.lock();
            auto& binding = visible->Binding.get();
            if (change.Migration && !binding.Textures.contains(*change.Migration))
            {
                continue;
            }
            change.Device->Commit();
            binding.Textures.merge(change.Added);
            for (const auto& [id, slot] : change.Rebound)
            {
                binding.Materials.at(id) = slot;
            }
            for (auto& [entity, lease] : change.Leases)
            {
                if (!lease.Handle)
                {
                    lease.Handle = lease.Pending.Take();
                }
                std::swap(binding.Active.at(entity).SoftTexture, lease.Handle);
            }
            for (const auto id : change.Removed)
            {
                if (!change.Device->WasRetired(binding.Textures.at(id)))
                {
                    continue;
                }
                binding.Textures.erase(id);
                auto& scenes = Owner.Active.at(id);
                scenes.erase(visible->Scene);
                if (scenes.empty())
                {
                    Owner.Active.erase(id);
                }
            }
        }
        Owner.Active.merge(Added);
        for (auto& [id, scenes] : Added)
        {
            Owner.Active.at(id).merge(scenes);
        }
        // 最近参与提交的目录仅供启动配置查询，重开始终由管理器按产品选择已接纳来源。
        std::swap(Owner.Catalog, Catalog);
    }
    void Abort() noexcept override
    {
        ReleaseReservations();
        Changes.clear();
    }

private:
    [[nodiscard]] bool Affected(const ShaderPipelineBinding& pipeline) const
    {
        return std::ranges::any_of(UpdatedShaders, [&](ProductId id) { return pipeline.Stages.contains(id); });
    }

    struct Lease
    {
        asset::AssetHandle<TextureAsset> Handle;
        asset::GroupHold<TextureAsset> Pending;
        std::uint64_t Revision{};
    };

    struct Replacement
    {
        std::weak_ptr<VisibleScene> Scene;
        std::optional<ProductId> Migration;
        std::unique_ptr<renderer::SceneChange> Device;
        std::map<ProductId, renderer::TextureId> Added;
        std::map<ProductId, renderer::TextureId> Shared;
        std::map<ProductId, RenderAssetBinding::MaterialSlot> Rebound;
        std::vector<ProductId> Removed;
        std::map<std::uint64_t, Lease> Leases;
    };

    void ReleaseReservations() noexcept
    {
        for (const auto& change : Changes)
        {
            for (const auto& [id, texture] : change.Added)
            {
                Owner.Reserved.erase({texture.Scene, id});
            }
        }
    }

    [[nodiscard]] static Status PrepareMaterial(RenderAssetBinding& binding, ProductId id,
                                                const MaterialAsset& material, ScenePlan& plan, Replacement& change,
                                                const asset::AssetSource* proposal, const Items& members)
    {
        auto target = material.BaseColor.GetProductId();
        const bool soft = material.Load == asset::LoadPolicy::kSoft;
        const auto access = binding.Access.lock();
        if (!access || access->Manager() == nullptr)
        {
            return Stale();
        }
        auto& slot = change.Rebound[id];
        slot.Id = binding.Materials.at(id).Id;
        // 未安装的 External 没有同组候选。仅该显式可选边可先绑定常驻纹理，
        // 下一次可见解析仍向管理器请求原件，取得真实失败或已接纳的新来源。
        if (proposal != nullptr && soft && material.Location == asset::LocationPolicy::kExternal &&
            proposal->FindProduct(target) == nullptr)
        {
            if (const auto fallback = access->GetDefaults().Substitute(target))
            {
                slot.FallbackFor = target;
                target = *fallback;
            }
        }
        plan.Targets.emplace(id, target);
        const auto* texture = material.BoundTexture;
        // 旧实例可能已全部退出，候选实例要等恢复成功才进入 Active。
        // 同组候选只在准备时可读，强持有推迟到管理器发布。组外目标仍须借用并复核版本。
        asset::AssetHandle<TextureAsset> ready;
        const auto* candidate = soft && members.contains(target) ? members.at(target) : nullptr;
        if (candidate != nullptr && candidate->Candidate != nullptr)
        {
            texture = candidate->Candidate->Get<TextureAsset>();
        }
        else if (soft)
        {
            auto held = asset::AssetRef<TextureAsset>(target).Get(*access->Manager());
            if (!held || !*held)
            {
                return Stale();
            }
            ready = std::move(*held);
            auto borrowed = ready.Borrow();
            if (!borrowed)
            {
                return std::unexpected(borrowed.error());
            }
            texture = borrowed->Get();
            plan.Borrowed.push_back(std::move(*borrowed));
        }
        for (const auto& [entity, active] : binding.Active)
        {
            if (active.MaterialId != id)
            {
                continue;
            }
            if (candidate != nullptr && candidate->Candidate != nullptr)
            {
                change.Leases[entity].Pending = candidate->Reservations.Reserve<TextureAsset>();
            }
            else if (soft)
            {
                auto held = ready.Share();
                if (!held || !*held)
                {
                    return Stale();
                }
                auto revision = held->Revision();
                if (!revision)
                {
                    return std::unexpected(revision.error());
                }
                change.Leases.emplace(entity, Lease{.Handle = std::move(*held), .Pending = {}, .Revision = *revision});
            }
            else if (active.SoftTexture)
            {
                change.Leases.try_emplace(entity);
            }
        }
        if (texture == nullptr || !Compatible(*texture))
        {
            return Stale();
        }
        plan.Bound.emplace(target, texture);
        return {};
    }

    [[nodiscard]] Status PrepareScene(const std::shared_ptr<VisibleScene>& scene, const Items& members)
    {
        auto& binding = scene->Binding.get();
        auto& change = Changes.emplace_back();
        change.Scene = scene;
        ScenePlan plan;
        for (const auto& [id, item] : members)
        {
            if (const auto it = binding.Meshes.find(id); it != binding.Meshes.end())
            {
                auto& mesh = plan.Meshes.emplace_back();
                mesh.Id = it->second;
                mesh.Source = MeshSource(binding.Access, id);
                if (item->Candidate != nullptr)
                {
                    const auto* candidate = item->Candidate->Get<MeshAsset>();
                    if (candidate == nullptr)
                    {
                        return Stale();
                    }
                    mesh.Upload = Input(*candidate, scene);
                }
            }
            if (item->Candidate != nullptr && binding.Materials.contains(id))
            {
                const auto* candidate = item->Candidate->Get<MaterialAsset>();
                if (candidate == nullptr)
                {
                    return Stale();
                }
                if (auto ready = PrepareMaterial(binding, id, *candidate, plan, change, &Catalog, members); !ready)
                {
                    return ready;
                }
            }
        }

        return PrepareSlots(scene, members, plan, change);
    }

    [[nodiscard]] Status PrepareSlots(const std::shared_ptr<VisibleScene>& scene, const Items& members, ScenePlan& plan,
                                      Replacement& change)
    {
        auto& binding = scene->Binding.get();
        std::set<renderer::TextureId> retained;
        std::set<renderer::TextureId> departing;
        for (const auto& [id, material] : binding.Materials)
        {
            if (!plan.Targets.contains(id))
            {
                retained.insert(material.Texture);
            }
            else
            {
                departing.insert(material.Texture);
            }
        }
        for (const auto& [id, slot] : binding.Textures)
        {
            if (departing.contains(slot) && !plan.Bound.contains(id))
            {
                // 其他组可能先解除剩余引用。提交时再决定是否退役，仍有用户时照常更新来源。
                plan.Retire.push_back(slot);
                change.Removed.push_back(id);
                if (!retained.contains(slot))
                {
                    continue;
                }
            }
            if (members.contains(id) || plan.Bound.contains(id))
            {
                plan.Indices.emplace(id, plan.Textures.size());
                auto& texture = plan.Textures.emplace_back();
                texture.Id = slot;
                if (members.contains(id))
                {
                    texture.Source = TextureSource(binding.Access, id);
                }
                if (members.contains(id) && members.at(id)->Candidate != nullptr)
                {
                    const auto* candidate = members.at(id)->Candidate->Get<TextureAsset>();
                    if (candidate == nullptr)
                    {
                        return Stale();
                    }
                    texture.Upload = Input(*candidate, scene);
                }
            }
        }
        for (const auto& [id, candidate] : plan.Bound)
        {
            if (!plan.Indices.contains(id))
            {
                plan.Indices.emplace(id, plan.Textures.size());
                auto& texture = plan.Textures.emplace_back();
                if (const auto reserved = Owner.Reserved.find({scene->Scene, id}); reserved != Owner.Reserved.end())
                {
                    if (members.contains(id) && members.at(id)->Candidate != nullptr)
                    {
                        return Stale();
                    }
                    texture.Id = reserved->second;
                    change.Shared.emplace(id, texture.Id);
                    continue;
                }
                texture.Upload = Input(*candidate, scene);
                texture.Source = TextureSource(binding.Access, id);
            }
        }
        for (const auto& [id, target] : plan.Targets)
        {
            const auto& material = binding.Materials.at(id);
            const auto index = plan.Indices.at(target);
            if (material.Texture != plan.Textures.at(index).Id)
            {
                plan.Materials.push_back({.Id = material.Id, .TextureIndex = index});
            }
        }

        // GroupItem 和具体 Hard 绑定仅借用到 PrepareGroup 返回。会话同步读完所有输入，
        // scene 是本次调用的保活凭证，任何视图都不进入跨安全点的结果。
        auto prepared = scene->Session.get().PrepareSceneChange({
            .Scene = scene->Scene,
            .Meshes = plan.Meshes,
            .Textures = plan.Textures,
            .Materials = plan.Materials,
            .Retire = plan.Retire,
            .RetireIfUnused = true,
        });
        if (!prepared)
        {
            return std::unexpected(prepared.error());
        }
        change.Device = std::move(*prepared);
        if (plan.Meshes.empty() && plan.Targets.empty() && plan.Indices.size() == 1 &&
            Migrations.contains(plan.Indices.begin()->first))
        {
            change.Migration = plan.Indices.begin()->first;
        }
        const auto ids = change.Device->TextureIds();
        for (const auto& [id, index] : plan.Indices)
        {
            if (!binding.Textures.contains(id) && !change.Shared.contains(id))
            {
                change.Added.emplace(id, ids.subspan(index).front());
                Added[id].emplace(scene->Scene, scene);
            }
        }
        for (const auto& [id, target] : plan.Targets)
        {
            change.Rebound.at(id).Texture = ids.subspan(plan.Indices.at(target)).front();
        }
        return {};
    }

    RenderAssetUpdates& Owner;
    asset::AssetSource Catalog;
    std::uint64_t VisibilityRevision;
    std::set<ProductId> Migrations;
    std::set<ProductId> UpdatedShaders;
    std::set<std::weak_ptr<ShaderPipelineBinding>, std::owner_less<>> CheckedPipelines;
    Index Expected;
    Index Added;
    std::vector<Replacement> Changes;
};

Status RenderAssetUpdates::Restore(ProductId id, const MaterialAsset& material)
{
    Change change(*this, Catalog);
    return change.Restore(id, material);
}

Result<std::unique_ptr<asset::GroupChange>>
RenderAssetUpdates::PrepareGroup(asset::UpdateReason /*reason*/, const asset::AssetSource& source,
                                 std::span<const asset::GroupItem> items) noexcept
{
    auto change = std::make_unique<Change>(*this, source);
    if (auto result = change->Prepare(items); !result)
    {
        return std::unexpected(result.error());
    }
    return change;
}
} // namespace pg::app::detail
