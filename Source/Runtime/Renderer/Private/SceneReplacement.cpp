#include "SceneReplacement.h"
#include "RenderSceneStore.h"
#include "SceneTransfers.h"

#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneResourceSource.h>
#include <cstddef>
#include <expected>
#include <limits>
#include <memory>
#include <utility>
#include <variant>

namespace pg::renderer::detail
{
namespace
{
[[nodiscard]] auto Invalid()
{
    return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kInvalidReference));
}

template <class Input>
[[nodiscard]] bool CanReplace(const SceneResource<Input>* resource)
{
    return resource != nullptr && resource->State == ResourceState::kReady &&
           std::holds_alternative<SceneSource<Input>>(resource->Source);
}
} // namespace

SceneReplacement::SceneReplacement(RendererSession& session, SceneId scene)
    : Session(session)
    , Scene(scene)
    , Device(session.Transfers->Generation())
{
    auto& lifetime = session.Scenes->Lifetime;
    if (!lifetime)
    {
        lifetime = std::make_shared<SceneId>(scene);
    }
    Lifetime = lifetime;
}

SceneReplacement::~SceneReplacement()
{
    if (Lifetime.expired())
    {
        return;
    }
    if (!Committed)
    {
        if (auto* records = Session.Scenes->Scenes.Find(Scene.Key))
        {
            for (const auto id : Reserved)
            {
                records->Textures.Erase(id.Key);
            }
        }
    }
    // 撤销和替换都只标记分配退役。屏障外再领取已完成的分配，无窗口时也能及时释放。
    Uploads.clear();
    Session.Transfers->Collect();
}

Result<std::unique_ptr<SceneChange>> SceneReplacement::Prepare(RendererSession& session,
                                                               const SceneChangeDesc& desc) noexcept
{
    auto* records = session.Scenes->Scenes.Find(desc.Scene.Key);
    if (records == nullptr)
    {
        return Invalid();
    }
    auto change = std::make_unique<SceneReplacement>(session, desc.Scene);
    if (auto result = change->PrepareResources(*records, desc); !result)
    {
        return std::unexpected(result.error());
    }
    if (auto result = change->PrepareBindings(*records, desc); !result)
    {
        return std::unexpected(result.error());
    }
    return change;
}

Status SceneReplacement::PrepareResources(SceneRecords& records, const SceneChangeDesc& desc)
{
    for (const auto& item : desc.Meshes)
    {
        const auto* current = records.Meshes.Find(item.Id.Key);
        if (item.Id.Scene != Scene || !CanReplace<MeshInput>(current) || !item.Source.Reopen ||
            Meshes.contains(item.Id))
        {
            return Invalid();
        }
        auto& next = Meshes[item.Id];
        next.Revision = current->Revision;
        next.Source = item.Source;
        if (item.Upload)
        {
            auto candidate = Session.Backend->PrepareMesh(item.Id, *item.Upload);
            if (!candidate)
            {
                return std::unexpected(candidate.error());
            }
            if (!*candidate || (*candidate)->Layout() == nullptr)
            {
                return Invalid();
            }
            next.Layout = *(*candidate)->Layout();
            Uploads.push_back(std::move(*candidate));
        }
    }
    for (const auto& item : desc.Textures)
    {
        auto id = item.Id;
        if (!item.Source.Reopen && item.Upload)
        {
            return Invalid();
        }
        if (id == TextureId{})
        {
            if (!item.Upload)
            {
                return Invalid();
            }
            id = {.Scene = Scene, .Key = records.Textures.Reserve()};
            Reserved.push_back(id);
            Uses[id].New = true;
        }
        else
        {
            const auto* current = records.Textures.Find(id.Key);
            if (id.Scene != Scene || Uses.contains(id))
            {
                return Invalid();
            }
            if (!item.Source.Reopen && records.Textures.IsReserved(id.Key))
            {
                Uses[id].AwaitPublication = true;
            }
            else
            {
                if (!CanReplace<TextureInput>(current))
                {
                    return Invalid();
                }
                Uses.emplace(id, TextureUse{
                                     .Revision = current->Revision,
                                     .SourceRevision = current->SourceRevision,
                                 });
            }
        }
        Ids.push_back(id);
        if (!item.Source.Reopen)
        {
            continue;
        }
        auto& next = Textures[id];
        next.Source = item.Source;
        next.State = ResourceState::kReady;
        if (item.Upload)
        {
            Uses.at(id).Upload = true;
            auto candidate = Session.Backend->PrepareTexture(id, *item.Upload);
            if (!candidate)
            {
                return std::unexpected(candidate.error());
            }
            if (!*candidate || (*candidate)->Layout() != nullptr)
            {
                return Invalid();
            }
            Uploads.push_back(std::move(*candidate));
        }
    }
    return {};
}

Status SceneReplacement::PrepareBindings(SceneRecords& records, const SceneChangeDesc& desc)
{
    for (const auto& item : desc.Materials)
    {
        const auto* material = records.Materials.Find(item.Id.Key);
        if (item.Id.Scene != Scene || material == nullptr || item.TextureIndex >= Ids.size() ||
            Bindings.contains(item.Id))
        {
            return Invalid();
        }
        const auto previous = material->Texture;
        const auto* texture = records.Textures.Find(previous.Key);
        if (!CanReplace<TextureInput>(texture))
        {
            return Invalid();
        }
        auto& use = Uses.try_emplace(previous,
                                     TextureUse{
                                         .Revision = texture->Revision,
                                         .SourceRevision = texture->SourceRevision,
                                     })
                        .first->second;
        ++use.Removed;
        const auto next = Ids.at(item.TextureIndex);
        ++Uses.at(next).Added;
        Bindings.emplace(item.Id, Binding{.Next = next, .Revision = material->Revision});
    }
    for (const auto id : desc.Retire)
    {
        if (!Uses.contains(id) || Uses.at(id).Removed == 0 || (!desc.RetireIfUnused && Textures.contains(id)) ||
            !Retired.try_emplace(id).second)
        {
            return Invalid();
        }
        auto& use = Uses.at(id);
        use.RequireRetirement = !desc.RetireIfUnused;
        if (use.RequireRetirement && (use.Added != 0 || records.Textures.Find(id.Key)->Users != use.Removed))
        {
            return Invalid();
        }
    }
    if (!Retired.empty())
    {
        records.Textures.PrepareErase();
    }
    return {};
}

Status SceneReplacement::Validate() const noexcept
{
    if (Committed || Lifetime.expired())
    {
        return Invalid();
    }
    if (const auto ready = Session.CanRender(RendererStage::kScene); !ready)
    {
        return ready;
    }
    const auto* records = Session.Scenes->Find(Scene);
    if (records == nullptr || Session.Transfers->Generation() != Device)
    {
        return Invalid();
    }
    // 同一场景可以有多个互不相关的组。只复核实际涉及的槽，不用全场景绘制版本互相否决。
    for (const auto& [id, next] : Meshes)
    {
        const auto* current = records->Meshes.Find(id.Key);
        if (current == nullptr || current->Revision != next.Revision)
        {
            return Invalid();
        }
    }
    for (const auto& [id, use] : Uses)
    {
        const auto* current = records->Textures.Find(id.Key);
        if (use.New)
        {
            if (!records->Textures.IsReserved(id.Key))
            {
                return Invalid();
            }
            continue;
        }
        if (use.AwaitPublication)
        {
            // 依赖前组的预留。只接受该代次首次发布的资源，不能覆盖其来源或已有持有。
            if (!CanReplace<TextureInput>(current) || current->SourceRevision != 1 || !use.ChangesBinding())
            {
                return Invalid();
            }
        }
        else if (current == nullptr || ((use.ChangesBinding() || use.Upload) && current->Revision != use.Revision) ||
                 (Textures.contains(id) && current->SourceRevision != use.SourceRevision))
        {
            return Invalid();
        }
        // 其他材质可能已换绑。同一材质由下方的 Revision 保护，只在最新计数上应用本组增减。
        if (current->Users < use.Removed ||
            use.Added > std::numeric_limits<std::size_t>::max() - (current->Users - use.Removed) ||
            (use.RequireRetirement && current->Users != use.Removed))
        {
            return Invalid();
        }
    }
    for (const auto& [id, binding] : Bindings)
    {
        const auto* current = records->Materials.Find(id.Key);
        if (current == nullptr || current->Revision != binding.Revision)
        {
            return Invalid();
        }
    }
    return {};
}

void SceneReplacement::Commit() noexcept
{
    auto& records = *Session.Scenes->Scenes.Find(Scene.Key);
    for (const auto& candidate : Uploads)
    {
        candidate->Commit();
    }
    for (auto& [id, next] : Meshes)
    {
        auto& current = *records.Meshes.Find(id.Key);
        current.Source.swap(next.Source);
        if (!next.Layout.Ranges.empty())
        {
            std::swap(current.Layout, next.Layout);
        }
        ++current.Revision;
    }
    for (auto& [id, next] : Textures)
    {
        if (auto* current = records.Textures.Find(id.Key))
        {
            current->Source.swap(next.Source);
        }
        else
        {
            records.Textures.Publish(id.Key, std::move(next));
        }
    }
    for (const auto& [id, use] : Uses)
    {
        auto& texture = *records.Textures.Find(id.Key);
        if (Textures.contains(id))
        {
            ++texture.SourceRevision;
        }
        texture.Users = texture.Users - use.Removed + use.Added;
        if (use.Upload)
        {
            ++texture.Revision;
        }
    }
    for (const auto& [id, binding] : Bindings)
    {
        auto& material = *records.Materials.Find(id.Key);
        material.Texture = binding.Next;
        ++material.Revision;
    }
    for (auto& [id, old] : Retired)
    {
        if (records.Textures.Find(id.Key)->Users != 0)
        {
            continue;
        }
        Session.Backend->ReleaseResource(id);
        old = std::move(*records.Textures.Find(id.Key));
        records.Textures.Erase(id.Key);
    }
    if (!Uploads.empty() || !Bindings.empty())
    {
        ++records.DrawRevision;
    }
    Committed = true;
}
} // namespace pg::renderer::detail
