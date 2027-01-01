#pragma once

#include <PanguRendererExport.h>
#include <RenderScene.h>
#include <Result.h>
#include <cstdint>
#include <optional>
#include <vector>

namespace pg::renderer::detail
{
class RenderSceneStore;

// 与样例 TriangleBinning.h.fsl 的 packTriangleData 对应。批次位于低八位，三角形从第十位开始。
inline constexpr unsigned kSceneBatchCapacity = 1U << 8U;
inline constexpr unsigned kSceneTriangleCapacity = 1U << (32U - 10U);
// 对应 TVB2 Filter 着色器的线程组大小、常量缓冲容量及场景允许的最大分块数。
inline constexpr unsigned kSceneFilterGroupSize = 256;
inline constexpr unsigned kSceneFilterGroupsPerChunk = 2048;
inline constexpr unsigned kSceneFilterChunkCount = 32;
inline constexpr unsigned kSceneFilterGroupCapacity = kSceneFilterGroupsPerChunk * kSceneFilterChunkCount;

struct SceneMeshRange
{
    std::uint32_t FirstIndex{};
    std::uint32_t IndexCount{};
    std::uint32_t VertexOffset{};
};

struct SceneMeshLayout
{
    std::uint32_t IndexCount{};
    std::uint32_t VertexCount{};
    std::vector<SceneMeshRange> Ranges;
};

struct SceneDrawRecord
{
    MeshId Mesh;
    SceneMeshRange Range;
    std::uint32_t MaterialIndex{};
    MeshTransform World;
};

struct SceneDrawData
{
    RenderView View;
    SceneId Scene{};
    std::uint64_t Revision{};
    std::vector<SceneDrawRecord> Records;
    // 与本帧稠密材质索引对应。GPU 资源按完整场景引用查找。
    std::vector<TextureId> Materials;
};

[[nodiscard]] Status ValidateSceneMesh(const SceneMeshLayout& mesh) noexcept;
[[nodiscard]] PG_RENDERER_API Result<SceneDrawData> BuildSceneDrawData(const RenderSceneStore& store, SceneId scene,
                                                                       const RenderView& view,
                                                                       std::optional<SceneId> right = {}) noexcept;
} // namespace pg::renderer::detail
