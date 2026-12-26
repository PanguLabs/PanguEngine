#pragma once

#include "SceneDrawData.h"

#include <Check.h>
#include <PanguRendererExport.h>
#include <RenderScene.h>
#include <Result.h>
#include <map>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
class FrameBackend;

template <typename Value>
class RenderSlots final
{
public:
    [[nodiscard]] RenderSlot Insert(std::uint64_t generation, Value value)
    {
        PG_CHECK(generation != 0, "Render slot generation exhausted");
        if (Free.empty())
        {
            const auto index = Slots.size();
            Slots.push_back({.Generation = generation, .Record = std::move(value)});
            return {.Index = index, .Generation = generation};
        }
        const auto index = Free.back();
        Free.pop_back();
        Slots.at(index) = {.Generation = generation, .Record = std::move(value)};
        return {.Index = index, .Generation = generation};
    }

    [[nodiscard]] RenderSlot Insert(Value value) { return Insert(++LastGeneration, std::move(value)); }

    [[nodiscard]] auto Find(this auto& self, RenderSlot key) noexcept
    {
        using Pointer = decltype(std::addressof(*self.Slots.at(key.Index).Record));
        if (key.Index >= self.Slots.size())
        {
            return Pointer{};
        }
        auto& slot = self.Slots.at(key.Index);
        return slot.Generation == key.Generation && slot.Record ? std::addressof(*slot.Record) : nullptr;
    }

    template <typename Visitor>
    void Visit(const Visitor& visit) const
    {
        for (std::size_t index = 0; index < Slots.size(); ++index)
        {
            const auto& slot = Slots.at(index);
            if (slot.Record)
            {
                visit(RenderSlot{.Index = index, .Generation = slot.Generation}, *slot.Record);
            }
        }
    }

    // 调用者已通过 Find 验证身份及全部依赖。
    void Erase(RenderSlot key)
    {
        Slots.at(key.Index).Record.reset();
        Free.push_back(key.Index);
    }

private:
    struct Slot
    {
        std::uint64_t Generation;
        std::optional<Value> Record;
    };

    std::vector<Slot> Slots;
    std::vector<std::size_t> Free;
    std::uint64_t LastGeneration{};
};

struct SceneFileResource
{
    std::string Key;
    std::size_t Users{};
};

struct SceneMesh : SceneFileResource
{
    SceneMeshLayout Layout;
};

struct SceneMaterial
{
    TextureId Texture;
    std::size_t Users{};
};

struct SceneRecords
{
    bool SyncComplete{true};
    std::uint64_t DrawRevision{};
    RenderSlots<SceneMesh> Meshes;
    RenderSlots<SceneFileResource> Textures;
    RenderSlots<SceneMaterial> Materials;
    RenderSlots<InstanceDesc> Instances;
};

// 会话线程独占。仅保存逻辑来源和依赖，设备重开不改变槽的身份。
class PG_RENDERER_API RenderSceneStore final
{
public:
    RenderSceneStore() = default;
    RenderSceneStore(const RenderSceneStore&) = delete;
    RenderSceneStore& operator=(const RenderSceneStore&) = delete;
    RenderSceneStore(RenderSceneStore&&) = delete;
    RenderSceneStore& operator=(RenderSceneStore&&) = delete;
    ~RenderSceneStore() = default;

    using FileMap = std::map<std::string, std::string>;
    [[nodiscard]] Status SetAssetFiles(FileMap files, std::string_view root, std::string_view project) noexcept;
    void ReportAssetFailure(std::string_view operation, std::string_view key, Error error,
                            std::string_view detail = {}) const noexcept;
    void Reset() noexcept
    {
        Files.clear();
        UpdatedTextures.clear();
        AssetRoot.clear();
        ProjectName.clear();
        Scenes = {};
    }
    [[nodiscard]] const std::string* ResolveMember(std::string_view key, std::string_view prefix) const noexcept;
    [[nodiscard]] const SceneRecords* Find(SceneId scene) const noexcept { return Scenes.Find(scene.Key); }
    [[nodiscard]] bool SetSyncComplete(SceneId scene, bool complete) noexcept
    {
        auto* records = Scenes.Find(scene.Key);
        if (records == nullptr)
        {
            return false;
        }
        records->SyncComplete = complete;
        return true;
    }
    [[nodiscard]] Status SetMeshLayout(MeshId mesh, const SceneMeshLayout& layout) noexcept;
    [[nodiscard]] Status RestoreResources(FrameBackend& backend) noexcept;
    [[nodiscard]] Status ReplaceTexture(FrameBackend& backend, std::string_view key, std::string_view member) noexcept;
    [[nodiscard]] SceneId CreateScene() noexcept;
    [[nodiscard]] Status DestroyScene(SceneId scene) noexcept;
    [[nodiscard]] Result<MeshId> RegisterMesh(SceneId scene, std::string_view key) noexcept;
    [[nodiscard]] Result<TextureId> RegisterTexture(SceneId scene, std::string_view key) noexcept;
    [[nodiscard]] Result<MaterialId> CreateMaterial(SceneId scene, TextureId texture) noexcept;
    [[nodiscard]] Result<InstanceId> AddInstance(SceneId scene, const InstanceDesc& desc) noexcept;
    [[nodiscard]] Status UpdateInstance(SceneId scene, InstanceId instance, const InstanceDesc& desc) noexcept;
    [[nodiscard]] Status RemoveInstance(SceneId scene, InstanceId instance) noexcept;
    [[nodiscard]] Status Release(SceneId scene, MeshId mesh) noexcept;
    [[nodiscard]] Status Release(SceneId scene, TextureId texture) noexcept;
    [[nodiscard]] Status Release(SceneId scene, MaterialId material) noexcept;
    // 指针仅在下一次场景变更之前有效。
    [[nodiscard]] const InstanceDesc* FindInstance(SceneId scene, InstanceId instance) const noexcept;

private:
    FileMap Files;
    std::set<std::string> UpdatedTextures;
    std::string AssetRoot;
    std::string ProjectName;
    RenderSlots<SceneRecords> Scenes;
};
} // namespace pg::renderer::detail
