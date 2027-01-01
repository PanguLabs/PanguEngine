#include "RenderAssetBinding.h"
#include "RenderAssetUpdates.h"
#include "RenderDefaults.h"
#include "SceneResourceBinding.h"

#include "HostAssetAccess.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetLoader.h>
#include <AssetManager.h>
#include <AssetRecipeEnvelope.h>
#include <AssetRef.h>
#include <AssetSource.h>
#include <RenderAssets.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneResourceSource.h>
#include <SceneTransform.h>
#include <ScopeAccess.h>
#include <World.h>
#include <WorldRenderScene.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <flecs.h>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::app::detail
{
namespace
{
[[nodiscard]] auto Reject(renderer::RendererError code)
{
    return std::unexpected(renderer::MakeRendererError(renderer::RendererStage::kScene, code));
}

[[nodiscard]] asset::ProductId Product(const scene::ResourceProduct& product)
{
    return {.Asset = {.Bytes = product.Asset}, .SubId = product.SubId};
}

} // namespace

renderer::MeshInput Input(const MeshAsset& mesh, renderer::InputPin pin)
{
    return {
        .Draws = mesh.Draws(),
        .Indices = mesh.Indices(),
        .Positions = mesh.Positions(),
        .Texcoords = mesh.Texcoords(),
        .DrawCount = mesh.DrawCount,
        .IndexCount = mesh.IndexCount,
        .IndexStride = mesh.IndexStride,
        .VertexCount = mesh.VertexCount,
        .Pin = std::move(pin),
    };
}

renderer::TextureInput Input(const TextureAsset& texture, renderer::InputPin pin)
{
    return {.Width = texture.Width, .Height = texture.Height, .Pixels = texture.Pixels(), .Pin = std::move(pin)};
}

namespace
{
template <class T>
[[nodiscard]] auto Pin(asset::AssetBorrow<T> borrow)
{
    return std::make_shared<asset::AssetBorrow<T>>(std::move(borrow));
}

// 宿主安全点内重读已接纳的块。该次校验与当前载荷的借用之间不会发生更新提交。
template <class T, class InputType>
[[nodiscard]] renderer::SceneSource<InputType> Source(std::weak_ptr<HostAssetAccess> access, asset::ProductId id)
{
    return {
        .Reopen = [access = std::move(access), id] -> Result<InputType>
        {
            const auto host = access.lock();
            if (!host || host->Manager() == nullptr)
            {
                return Reject(renderer::RendererError::kInvalidState);
            }
            auto& manager = *host->Manager();
            auto block = manager.ReopenBlock(id);
            if (!block)
            {
                return std::unexpected(block.error());
            }
            auto handle = asset::AssetRef<T>(id).Get(manager);
            if (!handle)
            {
                return std::unexpected(handle.error());
            }
            auto current = handle->Borrow();
            if (!current)
            {
                return std::unexpected(current.error());
            }
            struct Recovery
            {
                asset::BlockLease Block;
                asset::AssetBorrow<T> Borrow;
            };
            const auto pin = std::make_shared<Recovery>(std::move(*block), std::move(*current));
            return Input(*pin->Borrow, pin);
        },
    };
}

[[nodiscard]] std::string Origin(std::uint64_t entity, std::string_view kind)
{
    return std::format("entity={}.SceneRenderable.{}", entity, kind == "Texture" ? "Material.BaseColor" : kind);
}

[[nodiscard]] SceneResourceKind FailureKind(const asset::LoadReport& report)
{
    if (report.ExpectedKind == "Mesh")
    {
        return SceneResourceKind::kMesh;
    }
    return report.ExpectedKind == "Material" ? SceneResourceKind::kMaterial : SceneResourceKind::kTexture;
}

[[nodiscard]] bool MissingTexture(const asset::LoadReport& report)
{
    return report.Requested.Id == report.Id && report.Requested.Kind == "Texture" &&
           ((report.Stage == asset::LoadStage::kRead &&
             report.Failure == asset::MakeAssetError(asset::AssetError::kReadFailed)) ||
            (report.Stage == asset::LoadStage::kResolve && report.ActualKind == "Texture" &&
             report.Failure == asset::MakeAssetError(asset::AssetError::kNotInstalled)));
}
} // namespace

renderer::SceneSource<renderer::MeshInput> MeshSource(std::weak_ptr<HostAssetAccess> access, asset::ProductId id)
{
    return Source<MeshAsset, renderer::MeshInput>(std::move(access), id);
}

renderer::SceneSource<renderer::TextureInput> TextureSource(std::weak_ptr<HostAssetAccess> access, asset::ProductId id)
{
    return Source<TextureAsset, renderer::TextureInput>(std::move(access), id);
}

RenderAssetBinding::~RenderAssetBinding() { Unregister(); }

void RenderAssetBinding::Unregister() noexcept
{
    if (const auto access = Access.lock())
    {
        std::erase(access->Bindings, this);
        access->Updates->Remove(Visible);
    }
    Visible.reset();
}

Status RenderAssetBinding::Bind(const engine::EngineHost& host, const module::ScopeAccess<ecs::World>& world)
{
    Access = FindHostAssets(host);
    const auto access = Access.lock();
    if (!access)
    {
        // 旧绘制入口允许没有 Stage 装配，类型化引用在 Resolve 时必须持有本次装配的凭证。
        return {};
    }
    if (access->Manager() == nullptr)
    {
        return Reject(renderer::RendererError::kInvalidState);
    }
    auto client = access->Manager()->OpenClient();
    if (!client)
    {
        return std::unexpected(client.error());
    }
    Client = std::move(*client);
    World = world;
    access->Bindings.push_back(this);
    return {};
}

std::uint64_t RenderAssetBinding::ManagerInstance() const noexcept
{
    const auto access = Access.lock();
    return access ? access->Instance : 0;
}

const asset::LoadReport* RenderAssetBinding::TakeNewFailure() noexcept
{
    const auto pending = Pending.find(Current);
    if (pending == Pending.end())
    {
        return nullptr;
    }
    auto& candidate = pending->second.Geometry.Failure ? pending->second.Geometry : pending->second.Resources;
    if (!candidate.Failure || candidate.Reported)
    {
        return nullptr;
    }
    candidate.Reported = true;
    return &*candidate.Failure;
}

bool RenderAssetBinding::StillVisible(std::uint64_t entity, const Lease& held) const
{
    const auto world = World.TryBorrow();
    if (!world || !(*world)->Native().is_alive(entity))
    {
        return false;
    }
    const auto actor = (*world)->Native().entity(entity);
    const auto* renderable = actor.try_get<scene::SceneRenderable>();
    return renderable != nullptr && actor.enabled() && !actor.has(EcsNotQueryable) &&
           actor.enabled<scene::SceneRenderable>() && renderable->Mesh.Product && renderable->Material.Product &&
           Product(*renderable->Mesh.Product) == held.MeshId &&
           Product(*renderable->Material.Product) == held.MaterialId;
}

Status RenderAssetBinding::RetryAsset(const asset::LoadReport& failure) noexcept
{
    const auto access = Access.lock();
    if (!access || access->Manager() == nullptr)
    {
        return Reject(renderer::RendererError::kInvalidState);
    }
    return RetryVisible(*access, failure, this);
}

Status RenderAssetBinding::BeginSync()
{
    if (!Client)
    {
        return {};
    }
    const auto access = Access.lock();
    if (!access || access->Manager() == nullptr)
    {
        return Reject(renderer::RendererError::kInvalidState);
    }
    RestoreFailures.clear();
    for (auto& [_, candidate] : Pending)
    {
        candidate.Seen = false;
    }
    constexpr std::size_t kMaxDeliveries = 16;
    const auto pumped = access->Manager()->Pump(kMaxDeliveries);
    if (!pumped)
    {
        return std::unexpected(pumped.error());
    }
    return {};
}

Status RenderAssetBinding::Claim(Candidate& pending, RequestState& state, std::uint64_t entity)
{
    if (state.Failure && state.Failure->Failure)
    {
        return std::unexpected(*state.Failure->Failure);
    }
    if (!state.Request)
    {
        return {};
    }
    if (!state.Request->IsComplete())
    {
        return Reject(renderer::RendererError::kBusy);
    }
    auto request = std::move(state.Request);
    std::array<asset::LoadReport, 2> items;
    for (std::size_t i = 0; i < state.Count; ++i)
    {
        auto item = request->InspectItem(i);
        if (!item)
        {
            return std::unexpected(item.error());
        }
        if (item->Failure)
        {
            const auto cause = *item->Failure;
            // 共享的恢复请求只有一个入口位置。每个实体保存自己的位置及管理器给出的真实失败链。
            item->Requested.Origin = Origin(entity, item->Requested.Kind);
            state.Failure = std::move(*item);
            state.Reported = false;
            if (state.Failure->Requested.Kind != "Mesh")
            {
                pending.Held.SoftTexture = {};
            }
            return std::unexpected(cause);
        }
        items.at(i) = std::move(*item);
    }

    // 普通冷读可能是两个入口。Retry 总是单个入口，不能从已持有的其他资源推断类型。
    for (std::size_t i = 0; i < state.Count; ++i)
    {
        const auto claim = [&]<class T>(asset::AssetHandle<T>& handle) -> Status
        {
            auto result = request->Get<T>(i);
            if (!result)
            {
                return std::unexpected(result.error());
            }
            handle = std::move(*result);
            return {};
        };
        const auto& kind = items.at(i).Requested.Kind;
        Status result;
        if (kind == "Mesh")
        {
            result = claim(pending.Held.Mesh);
        }
        else if (kind == "Material")
        {
            result = claim(pending.Held.Material);
        }
        else
        {
            result = claim(pending.Held.SoftTexture);
            pending.SoftTarget = items.at(i).Id;
        }
        if (!result)
        {
            return result;
        }
    }
    return {};
}

Status RenderAssetBinding::Load(asset::AssetManager& manager, Candidate& pending)
{
    if (!Preview)
    {
        return LoadRole(manager, pending, pending.Resources, Role::kPair);
    }
    const auto geometry = LoadRole(manager, pending, pending.Geometry, Role::kMesh);
    const auto material = LoadRole(manager, pending, pending.Resources, Role::kMaterial);
    if (pending.Geometry.Request || pending.Resources.Request)
    {
        return Reject(renderer::RendererError::kBusy);
    }
    if (!material && !pending.Resources.Failure)
    {
        return material;
    }
    return !geometry ? geometry : material;
}

Status RenderAssetBinding::LoadRole(asset::AssetManager& manager, Candidate& pending, RequestState& state, Role role)
{
    if (!Client)
    {
        return Reject(renderer::RendererError::kInvalidState);
    }
    const auto matches = [&](const MaterialAsset& material)
    { return material.Load == asset::LoadPolicy::kSoft && pending.SoftTarget == material.BaseColor.GetProductId(); };
    if (role == Role::kMaterial && pending.SoftTarget && state.Failure && !pending.Held.Material)
    {
        // 上帧绘制的是旧绑定，当前材质可能已被新批次改绑到另一个 Soft 目标。
        auto current = asset::AssetRef<MaterialAsset>(pending.Held.MaterialId).Get(manager);
        if (current && *current)
        {
            pending.Held.Material = std::move(*current);
        }
    }
    if (role != Role::kMesh && pending.SoftTarget && pending.Held.Material && (state.Request || state.Failure))
    {
        const auto material = pending.Held.Material.Borrow();
        if (!material)
        {
            return std::unexpected(material.error());
        }
        if (!matches(**material))
        {
            state.Request.reset();
            state.Failure.reset();
            pending.Held.SoftTexture = {};
            pending.SoftTarget.reset();
        }
    }
    const auto claimed = Claim(pending, state, Current);
    if (state.Request)
    {
        return claimed;
    }
    const bool approved = state.Failure && state.ApprovedRetries.contains(state.Failure->Attempt);
    state.ApprovedRetries.clear();
    if (!claimed)
    {
        if (!state.Failure)
        {
            return claimed;
        }
        // 上次建立材质后实例提交仍可能失败。只允许用原件的持有进入下一次解析。
        if (role != Role::kMesh)
        {
            pending.Held.SoftTexture = {};
        }
        const auto& failure = *state.Failure;
        if (!manager.ShouldRefreshFailure(failure))
        {
            if (!approved)
            {
                return claimed;
            }
            // 发起方可能在 Pump 前退出。只有命中已获准的同一次故障，才用本场景的入口接续。
            auto retry = manager.Retry(failure, {.Client = *Client});
            if (!retry)
            {
                return std::unexpected(retry.error());
            }
            state.Failure.reset();
            state.Request = std::make_shared<asset::AssetLoadHandle>(std::move(*retry));
            state.Count = 1;
            return Reject(renderer::RendererError::kBusy);
        }
        state.Failure.reset();
    }
    auto& held = pending.Held;
    std::array<asset::LoadSpec, 2> cold;
    std::size_t count{};
    const auto acquire = [&]<class T>(asset::ProductId id, asset::AssetHandle<T>& handle) -> Status
    {
        if (!handle)
        {
            auto ready = asset::AssetRef<T>(id).Get(manager);
            if (!ready && ready.error() != asset::MakeAssetError(asset::AssetError::kTypeMismatch) &&
                ready.error() != asset::MakeAssetError(asset::AssetError::kNotAdmitted))
            {
                return std::unexpected(ready.error());
            }
            if (ready)
            {
                handle = std::move(*ready);
            }
            if (!handle)
            {
                constexpr auto kKind = asset::AssetType<T>::kKind;
                cold.at(count++) = {.Id = id, .Kind = std::string(kKind), .Origin = Origin(Current, kKind)};
            }
        }
        return {};
    };
    if (role != Role::kMaterial)
    {
        if (auto ready = acquire(held.MeshId, held.Mesh); !ready)
        {
            return ready;
        }
    }
    if (role != Role::kMesh)
    {
        if (auto ready = acquire(held.MaterialId, held.Material); !ready)
        {
            return ready;
        }
        if (held.Material && (held.Mesh || role == Role::kMaterial))
        {
            const auto material = held.Material.Borrow();
            if (!material)
            {
                return std::unexpected(material.error());
            }
            // 显式恢复可能在旧材质已释放后交付纹理，此时只认重新取得的父材质。
            if (held.SoftTexture && !matches(**material))
            {
                held.SoftTexture = {};
            }
            if ((*material)->Load == asset::LoadPolicy::kSoft)
            {
                pending.SoftTarget = (*material)->BaseColor.GetProductId();
                if (auto ready = acquire(*pending.SoftTarget, held.SoftTexture); !ready)
                {
                    return ready;
                }
            }
        }
    }
    if (count == 0)
    {
        return {};
    }
    auto load = manager.LoadBatch(std::span{cold}.first(count), {.Client = *Client});
    if (!load)
    {
        return std::unexpected(load.error());
    }
    state.Request = std::make_shared<asset::AssetLoadHandle>(std::move(*load));
    state.Count = count;
    return Reject(renderer::RendererError::kBusy);
}

Result<renderer::MaterialId> RenderAssetBinding::PrepareMaterial(renderer::RendererSession& session,
                                                                 renderer::SceneId scene, Lease& held,
                                                                 std::optional<asset::ProductId> substitute)
{
    if (const auto found = Materials.find(held.MaterialId); found != Materials.end())
    {
        if (found->second.FallbackFor && !substitute)
        {
            if (const auto failed = RestoreFailures.find(held.MaterialId); failed != RestoreFailures.end())
            {
                return std::unexpected(failed->second);
            }
            const auto material = held.Material.Borrow();
            if (!material)
            {
                return std::unexpected(material.error());
            }
            const auto access = Access.lock();
            if (!access || !Visible)
            {
                return Reject(renderer::RendererError::kInvalidState);
            }
            if (auto ready = access->Updates->Restore(held.MaterialId, **material); !ready)
            {
                RestoreFailures.emplace(held.MaterialId, ready.error());
                return std::unexpected(ready.error());
            }
        }
        return found->second.Id;
    }
    auto material = held.Material.Borrow();
    if (!material)
    {
        return std::unexpected(material.error());
    }
    const auto original = (*material)->BaseColor.GetProductId();
    const auto textureId = substitute.value_or(original);
    auto texture = Textures.find(textureId);
    if (texture == Textures.end())
    {
        renderer::TextureInput input;
        if ((*material)->Load == asset::LoadPolicy::kHard)
        {
            // BoundTexture 只由该次材质借用保护。
            if ((*material)->BoundTexture == nullptr)
            {
                return Reject(renderer::RendererError::kInvalidAsset);
            }
            const auto pin = Pin(std::move(*material));
            input = Input(*(*pin)->BoundTexture, pin);
        }
        else
        {
            auto borrowed = held.SoftTexture.Borrow();
            if (!borrowed)
            {
                return std::unexpected(borrowed.error());
            }
            const auto pin = Pin(std::move(*borrowed));
            input = Input(**pin, pin);
        }
        const auto loaded = session.LoadTexture(scene, std::move(input), TextureSource(Access, textureId));
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        texture = Textures.emplace(textureId, *loaded).first;
    }
    const auto created = session.CreateMaterial(scene, texture->second);
    if (!created)
    {
        return std::unexpected(created.error());
    }
    Materials.emplace(held.MaterialId, MaterialSlot{
                                           .Id = *created,
                                           .Texture = texture->second,
                                           .FallbackFor = substitute ? std::optional{original} : std::nullopt,
                                       });
    return *created;
}

bool RenderAssetBinding::UsePlaceholder(const HostAssetAccess& access, Candidate& pending, const Lease* previous,
                                        std::optional<asset::ProductId>& substitute) const
{
    // 失败角色仅复用真实旧持有或常驻默认项。另一角色已完成时必须能独立上屏。
    const auto& defaults = access.GetDefaults();
    const auto& manager = *access.Manager();
    Lease lease{
        .MeshId = pending.Held.MeshId,
        .MaterialId = pending.Held.MaterialId,
        .Mesh = std::move(pending.Held.Mesh),
        .Material = std::move(pending.Held.Material),
        .SoftTexture = std::move(pending.Held.SoftTexture),
    };
    if (pending.Geometry.Failure)
    {
        const bool keep = previous != nullptr && !previous->DefaultMesh;
        const auto id = keep ? std::optional{previous->MeshId} : defaults.PreviewMesh(lease.MeshId);
        if (!id)
        {
            return false;
        }
        auto mesh = asset::AssetRef<MeshAsset>(*id).Get(manager);
        if (!mesh || !*mesh)
        {
            return false;
        }
        lease.MeshId = *id;
        lease.Mesh = std::move(*mesh);
        lease.DefaultMesh = !keep;
    }
    if (pending.Resources.Failure)
    {
        const auto& report = *pending.Resources.Failure;
        // 纹理替代由所有使用该材质的实体共享，组提交或跨场景恢复会就地更新此槽。
        const bool keep =
            previous != nullptr && !previous->DefaultMaterial && !Materials.at(previous->MaterialId).FallbackFor;
        if (!keep && pending.SoftTarget == report.Id && lease.Material)
        {
            substitute = defaults.Substitute(report.Id, true);
        }
        if (!substitute)
        {
            const auto id = keep ? std::optional{previous->MaterialId} : defaults.PreviewMaterial(lease.MaterialId);
            if (!id)
            {
                return false;
            }
            auto material = asset::AssetRef<MaterialAsset>(*id).Get(manager);
            if (!material || !*material)
            {
                return false;
            }
            lease.MaterialId = *id;
            lease.Material = std::move(*material);
            lease.DefaultMaterial = !keep;
            const auto parent = lease.Material.Borrow();
            if (!parent)
            {
                return false;
            }
            if ((*parent)->Load == asset::LoadPolicy::kSoft)
            {
                auto texture = (*parent)->BaseColor.Get(manager);
                if (!texture || !*texture)
                {
                    return false;
                }
                lease.SoftTexture = std::move(*texture);
            }
        }
    }
    pending.Placeholder = std::move(lease);
    return true;
}

Result<renderer::InstanceDesc> RenderAssetBinding::Resolve(renderer::RendererSession& session, renderer::SceneId scene,
                                                           const scene::SceneRenderable& renderable,
                                                           const scene::AffineTransform& transform,
                                                           std::optional<SceneResourceFailure>* failure) noexcept
{
    const auto world = ToMeshTransform(transform);
    if (!world)
    {
        return std::unexpected(world.error());
    }
    const auto& mesh = renderable.Mesh.Product;
    const auto& material = renderable.Material.Product;
    if (!mesh || !material || !renderable.Mesh.Value.empty() || !renderable.Material.Value.empty() ||
        mesh->Kind != "Mesh" || material->Kind != "Material" || Product(*mesh).Asset == asset::AssetId{} ||
        Product(*material).Asset == asset::AssetId{})
    {
        return Reject(renderer::RendererError::kInvalidReference);
    }
    const auto access = Access.lock();
    if (!Client || !access || access->Manager() == nullptr)
    {
        return Reject(renderer::RendererError::kInvalidState);
    }
    const auto meshId = Product(*mesh);
    const auto materialId = Product(*material);
    const auto matches = [&](const Lease& held) { return held.MeshId == meshId && held.MaterialId == materialId; };
    const auto active = Active.find(Current);
    const bool displayed = active != Active.end() && matches(active->second);
    const auto current = [&]
    {
        return renderer::InstanceDesc{
            .Mesh = Meshes.at(active->second.MeshId),
            .Material = Materials.at(active->second.MaterialId).Id,
            .World = *world,
        };
    };
    if (displayed && !Materials.at(materialId).FallbackFor)
    {
        active->second.DefaultMesh = false;
        active->second.DefaultMaterial = false;
        Pending.erase(Current);
        return current();
    }
    auto& pending = Pending[Current];
    if (!matches(pending.Held) ||
        (displayed && pending.SoftTarget && pending.SoftTarget != Materials.at(materialId).FallbackFor))
    {
        pending = {};
        pending.Held.MeshId = meshId;
        pending.Held.MaterialId = materialId;
    }
    std::optional<asset::ProductId> substitute;
    pending.Placeholder.reset();
    if (const auto loaded = Load(*access->Manager(), pending); !loaded)
    {
        const auto& report = pending.Failure();
        pending.Seen = pending.Resources.Request || pending.Geometry.Request || report.has_value();
        if (!report || pending.Resources.Request || pending.Geometry.Request || report->Failure != loaded.error())
        {
            return std::unexpected(loaded.error());
        }
        if (failure != nullptr && !*failure)
        {
            failure->emplace(SceneResourceFailure{
                .Kind = FailureKind(*report),
                .Key = report->Member,
                .Cause = loaded.error(),
                .Report = report,
                .Substitutions = {},
            });
            if (Preview && (*failure)->Key.empty())
            {
                const auto& id = report->Id;
                (*failure)->Key = std::format("{}:{}", deployment::recipe::IdText(id.Asset.Bytes), id.SubId);
            }
        }
        if (Preview)
        {
            const auto* previous = active == Active.end() ? nullptr : &active->second;
            if (previous != nullptr && !previous->DefaultMesh && !previous->DefaultMaterial &&
                !Materials.at(previous->MaterialId).FallbackFor)
            {
                // 两项都是真实旧绑定时保护整幅画面，等待新组合就绪。
                pending.Held.Mesh = {};
                pending.Held.Material = {};
                pending.Held.SoftTexture = {};
                return current();
            }
            if (!UsePlaceholder(*access, pending, previous, substitute))
            {
                return std::unexpected(loaded.error());
            }
        }
        else
        {
            if (pending.SoftTarget == report->Id && MissingTexture(*report))
            {
                substitute = access->GetDefaults().Substitute(report->Id);
            }
            if (displayed || !substitute)
            {
                pending.Held.Mesh = {};
                pending.Held.Material = {};
            }
            if (!substitute)
            {
                return std::unexpected(loaded.error());
            }
            if (displayed)
            {
                return current();
            }
        }
    }
    auto& held = pending.Placeholder ? *pending.Placeholder : pending.Held;
    auto slot = Meshes.find(held.MeshId);
    if (slot == Meshes.end())
    {
        auto borrowed = held.Mesh.Borrow();
        if (!borrowed)
        {
            return std::unexpected(borrowed.error());
        }
        const auto pin = Pin(std::move(*borrowed));
        const auto loaded = session.LoadMesh(scene, Input(**pin, pin), MeshSource(Access, held.MeshId));
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        slot = Meshes.emplace(held.MeshId, *loaded).first;
    }
    if (substitute)
    {
        auto ready = asset::AssetRef<TextureAsset>(*substitute).Get(*access->Manager());
        if (!ready || !*ready)
        {
            return Reject(renderer::RendererError::kInvalidState);
        }
        held.SoftTexture = std::move(*ready);
    }
    const auto bound = PrepareMaterial(session, scene, held, substitute);
    if (!bound)
    {
        pending.Held.SoftTexture = {};
        return std::unexpected(bound.error());
    }
    return renderer::InstanceDesc{.Mesh = slot->second, .Material = *bound, .World = *world};
}

void RenderAssetBinding::Commit(std::uint64_t entity, bool typed)
{
    if (!typed)
    {
        Pending.erase(entity);
        VisibilityChanged |= Active.erase(entity) != 0;
    }
    else if (const auto candidate = Pending.find(entity); candidate != Pending.end())
    {
        auto& pending = candidate->second;
        auto& held = pending.Placeholder ? *pending.Placeholder : pending.Held;
        if (held.Material)
        {
            Active.insert_or_assign(entity, std::move(held));
            VisibilityChanged = true;
        }
        // 替代只提交显示持有，失败凭证仍归原请求，可供同源重试或接纳新批次后重查。
        if (!pending.Failure())
        {
            Pending.erase(candidate);
        }
    }
}

Status RenderAssetBinding::Sweep(renderer::RendererSession& session, renderer::SceneId scene,
                                 const std::set<renderer::MeshId>& meshes,
                                 const std::set<renderer::MaterialId>& materials) noexcept
{
    std::erase_if(Pending, [](const auto& item) { return !item.second.Seen; });
    Status outcome;
    const auto release = [&](auto id)
    {
        const auto result = session.RetireSceneResource(scene, id);
        if (!result && outcome)
        {
            outcome = result;
        }
        return result.has_value();
    };
    std::set<renderer::TextureId> textures;
    std::erase_if(Materials,
                  [&](const auto& item)
                  {
                      const auto& slot = item.second;
                      if (!materials.contains(slot.Id) && release(slot.Id))
                      {
                          return true;
                      }
                      textures.insert(slot.Texture);
                      return false;
                  });
    std::erase_if(Textures, [&](const auto& item) { return !textures.contains(item.second) && release(item.second); });
    std::erase_if(Meshes, [&](const auto& item) { return !meshes.contains(item.second) && release(item.second); });
    if (VisibilityChanged)
    {
        if (const auto access = Access.lock())
        {
            access->Updates->Register(*this, session, scene);
        }
        VisibilityChanged = false;
    }
    return outcome;
}

Status RenderAssetBinding::Detach(renderer::RendererSession& session, renderer::SceneId scene) noexcept
{
    Unregister();
    World = {};
    Pending.clear();
    if (auto swept = Sweep(session, scene, {}, {}); !swept)
    {
        return swept;
    }
    Active.clear();
    if (Client)
    {
        const auto access = Access.lock();
        if (access && access->Manager() != nullptr)
        {
            if (auto closed = access->Manager()->CloseClient(*Client); !closed)
            {
                return closed;
            }
        }
        Client.reset();
    }
    Access.reset();
    return {};
}
} // namespace pg::app::detail
