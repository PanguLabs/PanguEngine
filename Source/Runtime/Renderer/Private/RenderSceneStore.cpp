#include "RenderSceneStore.h"
#include "FrameBackend.h"
#include "SceneDrawData.h"

#include <Error.h>
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
namespace
{
[[nodiscard]] std::unexpected<Error> Reject(RendererError cause = RendererError::kInvalidReference) noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kScene, cause));
}

template <typename Records, typename Id, typename Table>
[[nodiscard]] auto* FindRecord(Records* records, SceneId owner, Id id, Table SceneRecords::* table) noexcept
{
    return records != nullptr && id.Scene == owner ? (records->*table).Find(id.Key) : nullptr;
}

struct InstanceResources
{
    SceneMesh* Mesh;
    SceneMaterial* Material;

    void Retain() const noexcept
    {
        ++Mesh->Users;
        ++Material->Users;
    }
};

[[nodiscard]] Result<InstanceResources> ValidateInstance(SceneRecords* records, SceneId scene,
                                                         const InstanceDesc& desc) noexcept
{
    auto* mesh = FindRecord(records, scene, desc.Mesh, &SceneRecords::Meshes);
    auto* material = FindRecord(records, scene, desc.Material, &SceneRecords::Materials);
    if (mesh == nullptr || material == nullptr)
    {
        return Reject();
    }
    if (!std::ranges::all_of(desc.World.Elements, [](float value) { return std::isfinite(value); }))
    {
        return Reject(RendererError::kInvalidTransform);
    }
    return InstanceResources{.Mesh = mesh, .Material = material};
}

// 实例存活期间，其两个依赖均无法单独释放。
void DropInstanceReferences(SceneRecords& records, const InstanceDesc& previous) noexcept
{
    --records.Meshes.Find(previous.Mesh.Key)->Users;
    --records.Materials.Find(previous.Material.Key)->Users;
}

template <typename Id, typename Resource>
[[nodiscard]] Result<Id> RegisterFile(SceneRecords* records, SceneId scene, std::string_view key,
                                      RenderSlots<Resource> SceneRecords::* table) noexcept
{
    if (records == nullptr || key.empty())
    {
        return Reject();
    }
    Resource file{};
    file.Key = key;
    return Id{.Scene = scene, .Key = (records->*table).Insert(std::move(file))};
}

template <typename Id, typename Resource>
[[nodiscard]] Status ReleaseFile(SceneRecords* records, SceneId scene, Id id,
                                 RenderSlots<Resource> SceneRecords::* table) noexcept
{
    const auto* resource = FindRecord(records, scene, id, table);
    if (resource == nullptr)
    {
        return Reject();
    }
    if (resource->Users != 0)
    {
        return Reject(RendererError::kBusy);
    }
    (records->*table).Erase(id.Key);
    return {};
}
} // namespace

const std::string* RenderSceneStore::ResolveMember(std::string_view key, std::string_view prefix) const noexcept
{
    const auto found = Files.find(std::string(key));
    if (found == Files.end() || !found->second.starts_with(prefix))
    {
        return nullptr;
    }
    std::string_view path{found->second};
    path.remove_prefix(prefix.size());
    if (path.find_first_of("\\:") != std::string_view::npos || path.contains(char{}))
    {
        return nullptr;
    }
    for (;;)
    {
        const auto separator = path.find('/');
        const auto component = path.substr(0, separator);
        if (component.empty() || component == "." || component == "..")
        {
            return nullptr;
        }
        if (separator == std::string_view::npos)
        {
            return &found->second;
        }
        path.remove_prefix(separator + 1);
    }
}

Status RenderSceneStore::SetMeshLayout(MeshId mesh, const SceneMeshLayout& layout) noexcept
{
    auto* records = Scenes.Find(mesh.Scene.Key);
    auto* resource = FindRecord(records, mesh.Scene, mesh, &SceneRecords::Meshes);
    if (resource == nullptr)
    {
        return Reject();
    }
    return ValidateSceneMesh(layout).transform(
        [&]
        {
            resource->Layout = layout;
            ++records->DrawRevision;
        });
}

namespace
{
[[nodiscard]] std::string_view AssetFailureReason(Error error) noexcept
{
    switch (GetRendererCause(error))
    {
    case RendererError::kAssetNotFound:
        return "file not found";
    case RendererError::kInvalidAsset:
    case RendererError::kInvalidVertex:
        return "invalid container or payload";
    case RendererError::kTextureExtentUnsupported:
        return "texture dimensions or aligned upload exceed device limits";
    case RendererError::kInvalidReference:
        return "invalid asset key or member";
    case RendererError::kDeviceLost:
        return "device lost";
    default:
        return "GPU allocation or upload failed";
    }
}
} // namespace

void RenderSceneStore::ReportAssetFailure(std::string_view operation, std::string_view key, Error error,
                                          std::string_view detail) const noexcept
{
    const auto file = Files.find(std::string(key));
    std::string path{"<unmapped>"};
    if (file != Files.end())
    {
        path = AssetRoot.empty() ? file->second : AssetRoot + '/' + file->second;
    }
    std::println(stderr, "Renderer {}: project={} key={} member={}: {}", operation, ProjectName, key, path,
                 detail.empty() ? AssetFailureReason(error) : detail);
}

Status RenderSceneStore::RestoreResources(FrameBackend& backend) noexcept
{
    Status restored;
    std::vector<std::pair<MeshId, SceneMeshLayout>> layouts;
    const auto reload = [&](const SceneFileResource& resource, std::string_view prefix, const auto& load)
    {
        if (!restored)
        {
            return;
        }
        const auto* member = ResolveMember(resource.Key, prefix);
        std::string_view detail;
        restored = member != nullptr ? load(*member, detail) : Status{Reject()};
        if (!restored)
        {
            ReportAssetFailure("recovery", resource.Key, restored.error(), detail);
        }
    };
    Scenes.Visit(
        [&](RenderSlot slot, const SceneRecords& scene)
        {
            const SceneId owner{.Key = slot};
            scene.Meshes.Visit(
                [&](RenderSlot key, const SceneMesh& mesh)
                {
                    reload(mesh, "Meshes/",
                           [&](std::string_view member, std::string_view& detail) -> Status
                           {
                               const MeshId id{.Scene = owner, .Key = key};
                               const auto loaded = backend.LoadMeshResource(id, member, detail);
                               if (!loaded)
                               {
                                   return loaded;
                               }
                               const auto& layout = backend.MeshLayout(id);
                               return ValidateSceneMesh(layout).transform([&] { layouts.emplace_back(id, layout); });
                           });
                });
            scene.Textures.Visit(
                [&](RenderSlot key, const SceneFileResource& texture)
                {
                    reload(
                        texture, "Textures/", [&](std::string_view member, std::string_view& detail)
                        { return backend.LoadTextureResource(TextureId{.Scene = owner, .Key = key}, member, detail); });
                });
        });
    if (restored)
    {
        for (auto& [id, layout] : layouts)
        {
            Scenes.Find(id.Scene.Key)->Meshes.Find(id.Key)->Layout = std::move(layout);
        }
    }
    return restored;
}

SceneId RenderSceneStore::CreateScene() noexcept
{
    // 场景代数跨会话分配，旧会话的引用无法命中新会话复用的同号槽。
    static constinit std::atomic<std::uint64_t> nextGeneration{1};
    const auto generation = nextGeneration.fetch_add(1, std::memory_order_relaxed);
    return {.Key = Scenes.Insert(generation, SceneRecords{})};
}

Status RenderSceneStore::DestroyScene(SceneId scene) noexcept
{
    if (Scenes.Find(scene.Key) == nullptr)
    {
        return Reject();
    }
    Scenes.Erase(scene.Key);
    return {};
}

Result<MeshId> RenderSceneStore::RegisterMesh(SceneId scene, std::string_view key) noexcept
{
    return RegisterFile<MeshId>(Scenes.Find(scene.Key), scene, key, &SceneRecords::Meshes);
}

Result<TextureId> RenderSceneStore::RegisterTexture(SceneId scene, std::string_view key) noexcept
{
    return RegisterFile<TextureId>(Scenes.Find(scene.Key), scene, key, &SceneRecords::Textures);
}

Result<MaterialId> RenderSceneStore::CreateMaterial(SceneId scene, TextureId texture) noexcept
{
    auto* records = Scenes.Find(scene.Key);
    auto* resource = FindRecord(records, scene, texture, &SceneRecords::Textures);
    if (resource == nullptr)
    {
        return Reject();
    }
    const auto slot = records->Materials.Insert({.Texture = texture});
    ++resource->Users;
    return MaterialId{.Scene = scene, .Key = slot};
}

Result<InstanceId> RenderSceneStore::AddInstance(SceneId scene, const InstanceDesc& desc) noexcept
{
    auto* records = Scenes.Find(scene.Key);
    const auto resources = ValidateInstance(records, scene, desc);
    if (!resources)
    {
        return std::unexpected(resources.error());
    }
    const auto slot = records->Instances.Insert(desc);
    resources->Retain();
    ++records->DrawRevision;
    return InstanceId{.Scene = scene, .Key = slot};
}

Status RenderSceneStore::UpdateInstance(SceneId scene, InstanceId instance, const InstanceDesc& desc) noexcept
{
    auto* records = Scenes.Find(scene.Key);
    auto* previous = FindRecord(records, scene, instance, &SceneRecords::Instances);
    if (previous == nullptr)
    {
        return Reject();
    }
    const auto resources = ValidateInstance(records, scene, desc);
    if (!resources)
    {
        return std::unexpected(resources.error());
    }
    if (*previous == desc)
    {
        return {};
    }
    DropInstanceReferences(*records, *previous);
    resources->Retain();
    *previous = desc;
    ++records->DrawRevision;
    return {};
}

Status RenderSceneStore::RemoveInstance(SceneId scene, InstanceId instance) noexcept
{
    auto* records = Scenes.Find(scene.Key);
    const auto* previous = FindRecord(records, scene, instance, &SceneRecords::Instances);
    if (previous == nullptr)
    {
        return Reject();
    }
    DropInstanceReferences(*records, *previous);
    records->Instances.Erase(instance.Key);
    ++records->DrawRevision;
    return {};
}

Status RenderSceneStore::Release(SceneId scene, MeshId mesh) noexcept
{
    return ReleaseFile(Scenes.Find(scene.Key), scene, mesh, &SceneRecords::Meshes);
}

Status RenderSceneStore::Release(SceneId scene, TextureId texture) noexcept
{
    return ReleaseFile(Scenes.Find(scene.Key), scene, texture, &SceneRecords::Textures);
}

Status RenderSceneStore::Release(SceneId scene, MaterialId material) noexcept
{
    auto* records = Scenes.Find(scene.Key);
    const auto* resource = FindRecord(records, scene, material, &SceneRecords::Materials);
    if (resource == nullptr)
    {
        return Reject();
    }
    if (resource->Users != 0)
    {
        return Reject(RendererError::kBusy);
    }
    --records->Textures.Find(resource->Texture.Key)->Users;
    records->Materials.Erase(material.Key);
    return {};
}

const InstanceDesc* RenderSceneStore::FindInstance(SceneId scene, InstanceId instance) const noexcept
{
    return FindRecord(Scenes.Find(scene.Key), scene, instance, &SceneRecords::Instances);
}
} // namespace pg::renderer::detail
