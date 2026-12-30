#pragma once

#include "SceneDrawData.h"

#include <Check.h>
#include <PanguRendererExport.h>
#include <RenderScene.h>
#include <Result.h>
#include <SceneResourceSource.h>
#include <map>
#include <variant>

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

    // 会话线程串行，准备阶段不修改槽表。仅供紧接着的 Insert(value) 使用。
    [[nodiscard]] RenderSlot Next() const noexcept
    {
        return {.Index = Free.empty() ? Slots.size() : Free.back(), .Generation = LastGeneration + 1};
    }

    [[nodiscard]] RenderSlot Insert(Value value) { return Insert(++LastGeneration, std::move(value)); }

    // 预留独占代次，并从空闲表摘除。Find 和 Visit 在发布前看不到它。
    [[nodiscard]] RenderSlot Reserve()
    {
        const auto key = Insert(Value{});
        Slots.at(key.Index).Record.reset();
        Slots.at(key.Index).Reserved = true;
        return key;
    }
    [[nodiscard]] bool IsReserved(RenderSlot key) const noexcept
    {
        return key.Index < Slots.size() && Slots.at(key.Index).Generation == key.Generation &&
               Slots.at(key.Index).Reserved;
    }
    void Publish(RenderSlot key, Value value)
    {
        auto& slot = Slots.at(key.Index);
        slot.Record.emplace(std::move(value));
        slot.Reserved = false;
    }
    void PrepareErase() { Free.reserve(Slots.capacity()); }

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
    void Visit(this auto& self, const Visitor& visit)
    {
        for (std::size_t index = 0; index < self.Slots.size(); ++index)
        {
            auto& slot = self.Slots.at(index);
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
        Slots.at(key.Index).Reserved = false;
        Free.push_back(key.Index);
    }

private:
    struct Slot
    {
        std::uint64_t Generation{};
        std::optional<Value> Record;
        bool Reserved{};
    };

    std::vector<Slot> Slots;
    std::vector<std::size_t> Free;
    std::uint64_t LastGeneration{};
};

enum class ResourceState : std::uint8_t
{
    kUninitialized,
    kUploading,
    kReady,
    kFailed,
    kRetiring,
};

template <typename T>
struct SceneResource
{
    std::variant<std::string, SceneSource<T>> Source;
    std::uint64_t Revision{};
    std::size_t Users{};
    ResourceState State = ResourceState::kUninitialized;
};

struct SceneTexture : SceneResource<TextureInput>
{
    std::uint64_t SourceRevision{};
};

struct SceneMesh : SceneResource<MeshInput>
{
    SceneMeshLayout Layout;
};

struct SceneMaterial
{
    TextureId Texture;
    std::uint64_t Revision{};
    std::size_t Users{};
};

struct SceneRecords
{
    bool SyncComplete{true};
    std::uint64_t DrawRevision{};
    RenderSlots<SceneMesh> Meshes;
    RenderSlots<SceneTexture> Textures;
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
        Lifetime.reset();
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
    // 仅接受刚登记且仍由会话独占的文件槽。
    void SetFileState(MeshId id, ResourceState state) noexcept
    {
        Scenes.Find(id.Scene.Key)->Meshes.Find(id.Key)->State = state;
    }
    void SetFileState(TextureId id, ResourceState state) noexcept
    {
        Scenes.Find(id.Scene.Key)->Textures.Find(id.Key)->State = state;
    }
    [[nodiscard]] Status SetMeshLayout(MeshId mesh, const SceneMeshLayout& layout) noexcept;
    [[nodiscard]] Result<MeshId> LoadMesh(FrameBackend& backend, SceneId scene, MeshInput input,
                                          SceneSource<MeshInput> source) noexcept;
    [[nodiscard]] Result<TextureId> LoadTexture(FrameBackend& backend, SceneId scene, TextureInput input,
                                                SceneSource<TextureInput> source) noexcept;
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
    friend class SceneReplacement;
    std::shared_ptr<const void> Lifetime;
    FileMap Files;
    std::set<std::string> UpdatedTextures;
    std::string AssetRoot;
    std::string ProjectName;
    RenderSlots<SceneRecords> Scenes;
};
} // namespace pg::renderer::detail
