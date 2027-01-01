#include "SceneDrawData.h"
#include "RenderScene.h"
#include "RenderSceneStore.h"
#include "RendererTypes.h"
#include "Result.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <map>
#include <optional>

namespace pg::renderer::detail
{
namespace
{
[[nodiscard]] auto Reject(RendererError cause) noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kScene, cause));
}
} // namespace

Status ValidateSceneMesh(const SceneMeshLayout& mesh) noexcept
{
    constexpr auto kMaximumBufferBytes = std::numeric_limits<std::uint32_t>::max();
    constexpr unsigned kPositionBytes = 3 * sizeof(float);
    if (mesh.Ranges.empty() || mesh.Ranges.size() > kSceneBatchCapacity || mesh.VertexCount == 0 ||
        mesh.VertexCount > kMaximumBufferBytes / kPositionBytes ||
        mesh.IndexCount > kMaximumBufferBytes / sizeof(std::uint32_t))
    {
        return Reject(RendererError::kInvalidVertex);
    }
    for (const auto& range : mesh.Ranges)
    {
        if (range.IndexCount == 0 || range.IndexCount % 3 != 0 || range.FirstIndex % 3 != 0 ||
            range.VertexOffset >= mesh.VertexCount || range.FirstIndex > mesh.IndexCount ||
            range.IndexCount > mesh.IndexCount - range.FirstIndex || range.IndexCount / 3 > kSceneTriangleCapacity)
        {
            return Reject(RendererError::kInvalidVertex);
        }
    }
    return {};
}

Result<SceneDrawData> BuildSceneDrawData(const RenderSceneStore& store, SceneId scene, const RenderView& view,
                                         std::optional<SceneId> right) noexcept
{
    if (!std::ranges::all_of(view.WorldToClip.Elements, [](float element) { return std::isfinite(element); }))
    {
        return Reject(RendererError::kInvalidTransform);
    }
    SceneDrawData data{.View = view, .Scene = scene, .Records = {}, .Materials = {}};
    std::map<MaterialId, std::uint32_t> indices;
    unsigned filterGroups{};
    Status status;
    const auto append = [&](SceneId id, float offset) -> Status
    {
        const auto* records = store.Find(id);
        if (records == nullptr)
        {
            return Reject(RendererError::kInvalidReference);
        }
        if (!records->SyncComplete)
        {
            return Reject(RendererError::kSceneSyncIncomplete);
        }

        data.Revision = std::max(data.Revision, records->DrawRevision);
        records->Instances.Visit(
            [&](RenderSlot, const InstanceDesc& instance)
            {
                if (!status)
                {
                    return;
                }
                const auto& ranges = records->Meshes.Find(instance.Mesh.Key)->Layout.Ranges;
                if (ranges.empty() || ranges.size() > kSceneBatchCapacity - data.Records.size())
                {
                    status = Reject(RendererError::kInvalidVertex);
                    return;
                }
                const auto [material, inserted] =
                    indices.try_emplace(instance.Material, static_cast<std::uint32_t>(indices.size()));
                if (inserted)
                {
                    data.Materials.push_back(records->Materials.Find(instance.Material.Key)->Texture);
                }
                auto world = instance.World;
                if (right)
                {
                    // 列主序，齐次坐标 x' = (x ± w) / 2，投影至各自的半幅。
                    for (std::size_t column = 0; column < world.Elements.size(); column += 4)
                    {
                        world.Elements.at(column) =
                            0.5F * (world.Elements.at(column) + (offset * world.Elements.at(column + 3)));
                    }
                }
                for (const auto& range : ranges)
                {
                    // 每个 primitive 独立分组，尾组三角形占用同一条 FilterBatchData。
                    const auto groups = (((range.IndexCount / 3U) - 1U) / kSceneFilterGroupSize) + 1U;
                    if (groups > kSceneFilterGroupCapacity - filterGroups)
                    {
                        status = Reject(RendererError::kInvalidVertex);
                        return;
                    }
                    filterGroups += groups;
                    data.Records.push_back({
                        .Mesh = instance.Mesh,
                        .Range = range,
                        .MaterialIndex = material->second,
                        .World = world,
                    });
                }
            });
        return status;
    };
    status = append(scene, -1.0F);
    if (status && right)
    {
        status = append(*right, 1.0F);
    }
    if (!status)
    {
        return std::unexpected(status.error());
    }
    return data;
}
} // namespace pg::renderer::detail
