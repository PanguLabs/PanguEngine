#pragma once

#include "../SceneDrawData.h"
#include <array>
#include <cstdint>
#include <optional>

struct Renderer;
struct Queue;
struct RenderTarget;
struct Pipeline;
struct Shader;
struct Cmd;
struct DescriptorSet;
struct Buffer;
struct QueryPool;

namespace pg::renderer::detail
{
class ForgeSceneResources;
class ForgeVisibilityBuffer2 final
{
public:
    [[nodiscard]] Status Prepare(Renderer& device, const RenderTarget& target, const SceneDrawData& scene,
                                 const ForgeSceneResources& resources) noexcept;
    void BeginFrame(Cmd* cmd, const RenderTarget& target, const SceneDrawData* scene, LinearColor clear) noexcept;
    void EndFrame(Cmd* cmd) noexcept;
    void ReadTiming(Renderer& device, Queue& queue) noexcept;
    void Record(Cmd* cmd, RenderTarget* target, LinearColor clear) noexcept;
    void Close(Renderer& device) noexcept;

private:
    void ResetTiming() noexcept;
    [[nodiscard]] bool OpenPipelines(Renderer& device, const RenderTarget& target) noexcept;
    [[nodiscard]] bool OpenFilterBatches(Renderer& device) noexcept;
    Buffer* Bins{};
    Buffer* Pixels{};
    Buffer* Uniform{};
    Buffer* FilterBatches{};
    RenderTarget* Depth{};
    DescriptorSet* Persistent{};
    DescriptorSet* PerFrame{};
    DescriptorSet* PerBatch{};
    DescriptorSet* PerDraw{};
    std::array<Shader*, 6> Shaders{};
    std::array<Pipeline*, 6> Pipelines{};
    QueryPool* Timestamps{};
    unsigned BinWords{};
    unsigned FilterChunkStride{};
    unsigned FilterGroupCount{};
    unsigned RasterChunks{};
    struct TimingConfiguration
    {
        SceneId Scene;
        std::uint64_t Revision;
        std::array<float, 16> WorldToClip;
        std::array<float, 4> Clear;
        unsigned Width;
        unsigned Height;
        bool operator==(const TimingConfiguration&) const noexcept = default;
    };
    std::optional<TimingConfiguration> Timing;
    std::array<std::uint64_t, 2> TotalTicks{};
    unsigned WarmupFrames{};
    unsigned TimingSamples{};
    bool Measuring{};
};
inline constexpr std::array kSceneShaders{
    "TVBClear.comp", "TVBBins.comp",  "TVBFilter.comp",  "TVBRaster.comp",  "TVBFullscreen.vert",
    "TVBDepth.frag", "TVBShade.frag", "default.rootsig", "compute.rootsig",
};
} // namespace pg::renderer::detail
