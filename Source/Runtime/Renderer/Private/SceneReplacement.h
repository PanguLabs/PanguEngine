#pragma once

#include "FrameBackend.h"
#include "RenderSceneStore.h"
#include <RenderScene.h>
#include <Result.h>
#include <SceneResourceSource.h>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace pg::renderer::detail
{
class SceneReplacement final : public SceneChange
{
public:
    [[nodiscard]] static Result<std::unique_ptr<SceneChange>> Prepare(RendererSession& session,
                                                                      const SceneChangeDesc& desc) noexcept;
    SceneReplacement(RendererSession& session, SceneId scene);
    ~SceneReplacement() override;
    SceneReplacement(const SceneReplacement&) = delete;
    SceneReplacement& operator=(const SceneReplacement&) = delete;
    SceneReplacement(SceneReplacement&&) = delete;
    SceneReplacement& operator=(SceneReplacement&&) = delete;
    [[nodiscard]] std::span<const TextureId> TextureIds() const noexcept override { return Ids; }
    [[nodiscard]] bool WasRetired(TextureId id) const noexcept override
    {
        return Retired.contains(id) && Retired.at(id).has_value();
    }
    [[nodiscard]] Status Validate() const noexcept override;
    void Commit() noexcept override;

private:
    struct Binding
    {
        TextureId Next;
        std::uint64_t Revision{};
    };
    struct TextureUse
    {
        std::uint64_t Revision{};
        std::uint64_t SourceRevision{};
        std::size_t Added{};
        std::size_t Removed{};
        bool New{};
        bool Upload{};
        bool AwaitPublication{};
        bool RequireRetirement{};
        [[nodiscard]] bool ChangesBinding() const { return Added != 0 || Removed != 0; }
    };

    [[nodiscard]] Status PrepareResources(SceneRecords& records, const SceneChangeDesc& desc);
    [[nodiscard]] Status PrepareBindings(SceneRecords& records, const SceneChangeDesc& desc);

    RendererSession& Session;
    std::weak_ptr<const void> Lifetime;
    SceneId Scene;
    std::uint64_t Device{};
    bool Committed{};
    std::vector<ResourceCommit> Uploads;
    std::map<MeshId, SceneMesh> Meshes;
    std::map<TextureId, SceneTexture> Textures;
    std::vector<TextureId> Ids;
    std::vector<TextureId> Reserved;
    std::map<MaterialId, Binding> Bindings;
    std::map<TextureId, TextureUse> Uses;
    std::map<TextureId, std::optional<SceneTexture>> Retired;
};
} // namespace pg::renderer::detail
