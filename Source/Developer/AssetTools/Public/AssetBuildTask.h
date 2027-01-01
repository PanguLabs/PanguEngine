#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <SceneContentTypes.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace pg::asset_tools
{
template <typename T>
using Result = std::expected<T, AssetIssue>;

enum class BuildTaskKind : std::uint8_t
{
    kScene,
    kMaterial,
    kInputMapping,
    kInputIndex,
    kMesh,
    kTexture,
};

struct BuildSettings
{
    std::string Target;
    std::string SceneFingerprint;
    std::string MaterialFingerprint;
    std::string InputFingerprint;
    std::string MeshFingerprint;
    std::string TextureFingerprint;
    std::string MeshSettings;
    std::uint32_t DeviceMaxTextureSize{8192};
    std::uint32_t DefaultTextureMaxSize{4096};
    std::uint32_t PublicTextureMaxSize{4096};
    std::uint32_t SceneVersion{1};
    std::uint32_t MaterialVersion{1};
    std::uint32_t InputVersion{1};
    std::uint32_t MeshVersion{1};
    std::uint32_t TextureVersion{1};
};

struct BuildInput
{
    FileRecord File;
    std::vector<std::byte> Bytes;
    std::filesystem::path RelativePath;
};

struct BuildKeyInput
{
    std::string Name;
    std::vector<std::byte> Bytes;
};

struct BuildOutput
{
    std::string Name;
    std::string Format;
    std::uint32_t Version{};
    ProductId Id;
    AssetKind Kind{};
    std::string Member;
    std::string Purpose;
    std::vector<PlannedReference> References;
};

struct BuildTask
{
    // 编排器直接填写任务数据，只有保存判权来源的快照需要封装。
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    BuildTaskKind Kind{};
    CookOwner Owner;
    bool SharedEngine{};
    std::string SourceKey;
    std::string Generator;
    std::uint32_t AlgorithmVersion{};
    std::string Fingerprint;
    std::string Target;
    std::string MeshSettings;
    std::uint32_t TextureMaxSize{};
    std::vector<BuildInput> Inputs;
    std::vector<BuildKeyInput> KeyInputs;
    std::vector<BuildOutput> Outputs;
    std::vector<PlannedInitialMapping> InitialMappings;
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)
    [[nodiscard]] const RegistrySnapshot* Registry() const { return Snapshot.get(); }
    [[nodiscard]] const std::shared_ptr<const RegistrySnapshot>& GetRegistrySnapshot() const { return Snapshot; }

private:
    friend Result<std::vector<BuildTask>> PlanTasks(const CookPlan& plan, const BuildSettings& settings);
    // 任务创建后保留原轮次依赖声明，与构建内容的键独立。
    std::shared_ptr<const RegistrySnapshot> Snapshot;
};

struct BuildSceneResource
{
    std::string Key;
    PlannedReference Reference;
};

struct BuildScene
{
    scene::SceneRecipe Recipe;
    std::vector<BuildSceneResource> Resources;
    std::string CanonicalSchema;
};

// 合成前用临时令牌标记引用位置，合成后只解析实际生效的覆盖。
void MarkSceneResources(scene::SceneDocument& document, const SourceAnalysis& analysis,
                        std::vector<ReferenceSite>& sites);
[[nodiscard]] Result<void> ProjectSceneResources(scene::Composition& composition, const RegistrySnapshot& snapshot,
                                                 std::span<const ReferenceSite> sites);
[[nodiscard]] Result<BuildScene> ComposeBuildScene(const BuildTask& task);
[[nodiscard]] Result<std::vector<BuildTask>> PlanTasks(const CookPlan& plan, const BuildSettings& settings);
[[nodiscard]] std::string BuildProductMember(AssetKind kind, ProductId id, const FileRecord& source);
} // namespace pg::asset_tools
