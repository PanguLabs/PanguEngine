#include "ForgeVisibilityBuffer2.h"
#include "../SceneDrawData.h"
#include "ForgeSceneCapabilities.h"
#include "ForgeSceneResources.h"
#include <RendererTypes.h>
#include <Result.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <Common_3/Resources/ResourceLoader/Interfaces/IResourceLoader.h>
#include <Common_3/Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_base.h>
#include <Common_3/Utilities/Interfaces/ILog.h> // IWYU pragma: keep
#include <Common_3/Utilities/Log/Log.h>

// Forge 必须先由 IGraphics 选定后端，再展开共享 SRT 资源声明。
#include <Common_3/Graphics/FSL/defaults.h>
#include <Common_3/Renderer/VisibilityBuffer2/Shaders/FSL/VisibilityBufferStructs.h.fsl>
#ifdef DIRECT3D12
#include <Common_3/Graphics/FSL/d3d12_srt.h>
#elifdef VULKAN
#include <Common_3/Graphics/FSL/vulkan_srt.h>
#else
#include <Common_3/Graphics/FSL/metal_srt.h>
#endif
#include <TVB2/Scene.srt.h>
#ifdef DIRECT3D12
#include "ForgeTimestampPool.h"
#include <Common_3/Utilities/Interfaces/IMemory.h>
#endif
#ifdef VULKAN
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/volk/volk.h>
#endif
#ifdef Status
#undef Status
#endif

namespace pg::renderer::detail
{
namespace
{
constexpr unsigned kWarmupFrames = 16;
constexpr unsigned kTimingSamples = 60;
constexpr unsigned kFrameQuery = 0;
constexpr unsigned kVisibilityQuery = 1;
constexpr unsigned kQueryCount = 2;
struct GpuTimeRange
{
    std::uint64_t Start{};
    std::uint64_t End{};

    [[nodiscard]] constexpr bool Includes(const GpuTimeRange& inner) const noexcept
    {
        return Start <= inner.Start && inner.Start < inner.End && inner.End <= End;
    }
};
static_assert(GpuTimeRange{.Start = 10, .End = 20}.Includes({.Start = 12, .End = 19}));
static_assert(!GpuTimeRange{.Start = 10, .End = 20}.Includes({.Start = 8, .End = 9}));
static_assert(!GpuTimeRange{.Start = 10, .End = 20}.Includes({.Start = 19, .End = 21}));
constexpr unsigned kBinSize = 128;
constexpr unsigned kFilterChunkBytes = kSceneFilterGroupsPerChunk * sizeof(FilterBatchData);
static_assert(sizeof(FilterBatchData) == 32);
enum class Stage : std::uint8_t
{
    kClear,
    kBins,
    kFilter,
    kRaster,
    kDepth,
    kShade,
};
using enum Stage;
struct GpuRecord
{
    MeshTransform World;
    std::array<std::uint32_t, 4> Address{};
};
struct SceneFrame
{
    MeshTransform WorldToClip;
    std::array<std::uint32_t, 4> Extent{};
    std::array<GpuRecord, kSceneBatchCapacity> Records;
};
static_assert(sizeof(GpuRecord) == 80 && offsetof(SceneFrame, Records) == 80);

auto Reject(RendererError error) noexcept { return std::unexpected(MakeRendererError(RendererStage::kSubmit, error)); }
#ifdef VULKAN
constexpr std::string_view kBackend = PG_PLATFORM_ANDROID ? "Android Vulkan" : "Linux Vulkan";
#elifdef METAL
constexpr std::string_view kBackend = PG_PLATFORM_IOS ? "iOS Metal" : "macOS Metal";
#else
constexpr std::string_view kBackend = "Windows D3D12";
#endif

[[nodiscard]] Status CheckSceneCapabilities(const Renderer& device) noexcept
{
#ifdef VULKAN
    if (const auto required = RequireSceneCapabilities(
            kBackend,
            {
                {.Name = "64-bit atomics", .Required = 1, .Actual = device.pGpu->m64BitAtomicsSupported},
                {.Name = "descriptor indexing", .Required = 1, .Actual = device.pGpu->mDescriptorIndexingExtension},
            });
        !required)
    {
        return required;
    }
    VkPhysicalDeviceDescriptorIndexingFeatures indexing{};
    indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &indexing;
    vkGetPhysicalDeviceFeatures2(device.pGpu->mVk.pGpu, &features);
    if (const auto required = RequireSceneCapabilities(
            kBackend,
            {
                {.Name = "shaderInt64", .Required = 1, .Actual = features.features.shaderInt64},
                {
                    .Name = "shaderSampledImageArrayNonUniformIndexing",
                    .Required = 1,
                    .Actual = indexing.shaderSampledImageArrayNonUniformIndexing,
                },
                {
                    .Name = "shaderStorageBufferArrayNonUniformIndexing",
                    .Required = 1,
                    .Actual = indexing.shaderStorageBufferArrayNonUniformIndexing,
                },
            });
        !required)
    {
        return required;
    }
    return RequireVulkanSceneLimits(kBackend, device.pGpu->mVk.mGpuProperties.properties.limits, kFilterChunkBytes);
#elifdef METAL
    return RequireSceneCapabilities(
        kBackend, {
                      {.Name = "64-bit atomics", .Required = 1, .Actual = device.pGpu->m64BitAtomicsSupported},
                      {
                          .Name = "argument buffer tier",
                          .Required = 2,
                          .Actual = device.pDevice.argumentBuffersSupport == MTLArgumentBuffersTier2 ? 2U : 1U,
                      },
                  });
#else
    return RequireSceneCapabilities(
        kBackend, {{.Name = "64-bit atomics", .Required = 1, .Actual = device.pGpu->m64BitAtomicsSupported}});
#endif
}
void Barrier(Cmd* cmd, Buffer* buffer)
{
    BufferBarrier barrier{};
    barrier.pBuffer = buffer;
    barrier.mCurrentState = RESOURCE_STATE_UNORDERED_ACCESS;
    barrier.mNewState = RESOURCE_STATE_UNORDERED_ACCESS;
    cmdResourceBarrier(cmd, 1, &barrier, 0, nullptr, 0, nullptr);
}
} // namespace

bool ForgeVisibilityBuffer2::OpenPipelines(Renderer& device, const RenderTarget& target) noexcept
{
    for (unsigned i = 0; i < Shaders.size(); ++i)
    {
        ShaderLoadDesc program{};
        if (i < std::to_underlying(kDepth))
        {
            program.mComp.pFileName = kSceneShaders.at(i);
        }
        else
        {
            program.mVert.pFileName = kSceneShaders.at(4);
            program.mFrag.pFileName = kSceneShaders.at(i + 1);
        }
        addShader(&device, &program, &Shaders.at(i));
        if (Shaders.at(i) == nullptr)
        {
            return false;
        }
        PipelineDesc desc{};
        auto format = target.mFormat;
        RasterizerStateDesc raster{};
        raster.mCullMode = CULL_MODE_NONE;
        raster.mScissor = true;
        DepthStateDesc depth{};
        if (i < std::to_underlying(kDepth))
        {
            desc.mType = PIPELINE_TYPE_COMPUTE;
            // mType 已设为计算管线。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            desc.mComputeDesc.pShaderProgram = Shaders.at(i);
        }
        else
        {
            // 此分支使用 Forge 图形管线描述。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            auto& graphics = desc.mGraphicsDesc;
            desc.mType = PIPELINE_TYPE_GRAPHICS;
            graphics.pShaderProgram = Shaders.at(i);
            graphics.pRasterizerState = &raster;
            graphics.mSampleCount = target.mSampleCount;
            graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;
            graphics.pDepthState = &depth;
            graphics.mDepthStencilFormat = TinyImageFormat_D32_SFLOAT;
            depth.mDepthTest = true;
            if (i == std::to_underlying(kDepth))
            {
                depth.mDepthWrite = true;
                depth.mDepthFunc = CMP_ALWAYS;
            }
            else
            {
                depth.mDepthFunc = CMP_EQUAL;
                graphics.mRenderTargetCount = 1;
                graphics.pColorFormats = &format;
            }
        }
#ifdef VULKAN
        std::array layouts{
            SRT_LAYOUT_DESC(SceneVisibilitySrt, Persistent),
            SRT_LAYOUT_DESC(SceneVisibilitySrt, PerFrame),
            SRT_LAYOUT_DESC(SceneVisibilitySrt, PerBatch),
            SRT_LAYOUT_DESC(SceneVisibilitySrt, PerDraw),
        };
        desc.pLayouts = layouts.data();
        desc.mLayoutCount = layouts.size();
#endif
        addPipeline(&device, &desc, &Pipelines.at(i));
        // D3D12 的 Pipeline 联合体存放原生 PSO。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
        if (Pipelines.at(i) == nullptr
#ifdef DIRECT3D12
            || Pipelines.at(i)->mDx.pPipelineState == nullptr // NOLINT(cppcoreguidelines-pro-type-union-access)
#elifdef VULKAN
            || Pipelines.at(i)->mVk.pPipeline == VK_NULL_HANDLE
#else
            || (i < std::to_underlying(kDepth) ? Pipelines.at(i)->pComputePipelineState == nil
                                               : Pipelines.at(i)->pRenderPipelineState == nil)
#endif
        )
        {
            return false;
        }
    }
    return true;
}

bool ForgeVisibilityBuffer2::OpenFilterBatches(Renderer& device) noexcept
{
    const auto alignment = static_cast<std::uint64_t>(std::max(1U, device.pGpu->mUniformBufferAlignment));
    const auto stride = ((kFilterChunkBytes + alignment - 1) / alignment) * alignment;
    const auto bytes = stride * kSceneFilterChunkCount;
    if (bytes > std::numeric_limits<std::uint32_t>::max())
    {
        return false;
    }
    BufferLoadDesc load{};
    load.ppBuffer = &FilterBatches;
    load.mDesc.mSize = bytes;
    load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    // 按分块绑定常量缓冲，D3D12 的单个 CBV 无法覆盖整个批次缓冲。
    load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT | BUFFER_CREATION_FLAG_NO_DESCRIPTOR_VIEW_CREATION;
#ifdef VULKAN
    // 批次在提交前直接写入映射内存，Vulkan 分配必须满足 HOST_COHERENT。
    load.mDesc.mFlags |= BUFFER_CREATION_FLAG_HOST_COHERENT;
#endif
    load.mDesc.mDescriptors = DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    load.mDesc.mStartState = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    load.mDesc.pName = "TVB2 filter batches";
    addResource(&load, nullptr);
    if (!HasNativeBuffer(FilterBatches) || FilterBatches->mSize < bytes || FilterBatches->pCpuMappedAddress == nullptr)
    {
        return false;
    }
    FilterChunkStride = static_cast<unsigned>(stride);
    DescriptorData batch{};
    batch.mIndex = SRT_RES_IDX(SceneVisibilitySrt, PerBatch, gBatches);
    // PerBatch 的每个描述符绑定同一常量缓冲内的一个分块。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    batch.ppBuffers = &FilterBatches;
    for (unsigned i = 0; i < kSceneFilterChunkCount; ++i)
    {
        DescriptorDataRange range{.mOffset = i * FilterChunkStride, .mSize = kFilterChunkBytes, .mStructStride = 0};
        batch.pRanges = &range;
        updateDescriptorSet(&device, i, PerBatch, 1, &batch);
    }
    return true;
}

Status ForgeVisibilityBuffer2::Prepare(Renderer& device, const RenderTarget& target, const SceneDrawData& scene,
                                       const ForgeSceneResources& resources) noexcept
{
    const auto width = target.mWidth;
    const auto height = target.mHeight;
    const unsigned columns = (width + kBinSize - 1) / kBinSize;
    const unsigned rows = (height + kBinSize - 1) / kBinSize;
    std::uint64_t triangles{};
    for (const auto& record : scene.Records)
    {
        triangles += record.Range.IndexCount / 3U;
    }
    // 每个大三角在单个 bin 最多出现一次。以场景三角总数作每 bin 的上界，无截断。
    const auto words = static_cast<std::uint64_t>(rows) * columns * (1 + triangles);
    const auto pixels = static_cast<std::uint64_t>(width) * height;
#ifdef VULKAN
    const auto storageRange = device.pGpu->mVk.mGpuProperties.properties.limits.maxStorageBufferRange;
#else
    const std::optional<std::uint32_t> storageRange;
#endif
    if (const auto valid = CheckSceneFrameSize(kBackend, pixels, words, storageRange); !valid)
    {
        return valid;
    }
    RasterChunks = static_cast<unsigned>(std::min<std::uint64_t>(64U, triangles));
    if (Pipelines.front() == nullptr)
    {
        const auto fail = [&](RendererError error)
        {
            Close(device);
            return Reject(error);
        };
        if (const auto supported = CheckSceneCapabilities(device); !supported)
        {
            return supported;
        }
        if (!OpenPipelines(device, target))
        {
            return fail(RendererError::kShaderUnavailable);
        }
        BufferLoadDesc load{};
        load.ppBuffer = &Uniform;
        load.mDesc.mSize = sizeof(SceneFrame);
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
        load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
#ifdef VULKAN
        load.mDesc.mFlags |= BUFFER_CREATION_FLAG_HOST_COHERENT;
#endif
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        load.mDesc.mStartState = RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        addResource(&load, nullptr);
        load = {};
        load.ppBuffer = &Pixels;
        load.mDesc.mSize = pixels * 8;
        load.mDesc.mElementCount = static_cast<unsigned>(pixels);
        load.mDesc.mStructStride = 8;
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_RW_BUFFER;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY;
        load.mDesc.mStartState = RESOURCE_STATE_UNORDERED_ACCESS;
        addResource(&load, nullptr);
        if (!HasNativeBuffer(Pixels) || Pixels->mSize < pixels * 8 || !HasNativeBuffer(Uniform) ||
            Uniform->mSize < sizeof(SceneFrame) || (Uniform->pCpuMappedAddress == nullptr))
        {
            return fail(RendererError::kInvalidState);
        }
        // Forge 的 SampleCount 没有零值，紧接着使用当前目标的采样数。
        RenderTargetDesc depth{}; // NOLINT(bugprone-invalid-enum-default-initialization)
        depth.mSampleCount = target.mSampleCount;
        depth.mWidth = width;
        depth.mHeight = height;
        depth.mArraySize = depth.mDepth = depth.mMipLevels = 1;
        depth.mFormat = TinyImageFormat_D32_SFLOAT;
        depth.mStartState = RESOURCE_STATE_DEPTH_WRITE;
        addRenderTarget(&device, &depth, &Depth);
        if (Depth == nullptr || Depth->pTexture == nullptr
#ifdef DIRECT3D12
            || Depth->pTexture->mDx.pResource == nullptr
#elifdef VULKAN
            || Depth->pTexture->mVk.pImage == VK_NULL_HANDLE
#else
            || Depth->pTexture->pTexture == nil
#endif
        )
        {
            return fail(RendererError::kInvalidState);
        }
        const DescriptorSetDesc persistent = SRT_SET_DESC(SceneVisibilitySrt, Persistent, 1, 0);
        const DescriptorSetDesc frame = SRT_SET_DESC(SceneVisibilitySrt, PerFrame, 1, 0);
        const DescriptorSetDesc batch = SRT_SET_DESC(SceneVisibilitySrt, PerBatch, kSceneFilterChunkCount, 0);
        const DescriptorSetDesc draw = SRT_SET_DESC(SceneVisibilitySrt, PerDraw, 1, 0);
        addDescriptorSet(&device, &persistent, &Persistent);
        addDescriptorSet(&device, &frame, &PerFrame);
        addDescriptorSet(&device, &batch, &PerBatch);
        addDescriptorSet(&device, &draw, &PerDraw);
        if (Persistent == nullptr || PerFrame == nullptr || PerBatch == nullptr || PerDraw == nullptr ||
            !OpenFilterBatches(device))
        {
            return fail(RendererError::kInvalidState);
        }
#if defined(DIRECT3D12) || defined(VULKAN)
        const QueryPoolDesc query{
#ifdef DIRECT3D12
            // 固定 Forge 先尝试命名 heap，再向调用方返回。空名称会跳过调试命名。
            .pName = nullptr,
#else
            .pName = "TVB2 stages",
#endif
            .mType = QUERY_TYPE_TIMESTAMP,
            .mQueryCount = kQueryCount,
            .mNodeIndex = 0,
        };
        if (device.pGpu->mTimestampQueries)
        {
            initQueryPool(&device, &query, &Timestamps);
#ifdef DIRECT3D12
            if (!HasNativeTimestampPool(Timestamps))
            {
                return fail(RendererError::kInvalidState);
            }
#endif
        }
#endif
    }
    if (words > BinWords)
    {
        Buffer* bins = nullptr;
        BufferLoadDesc load{};
        load.ppBuffer = &bins;
        load.mDesc.mSize = words * sizeof(std::uint32_t);
        load.mDesc.mElementCount = static_cast<unsigned>(words);
        load.mDesc.mStructStride = sizeof(std::uint32_t);
        load.mDesc.mDescriptors = DESCRIPTOR_TYPE_RW_BUFFER;
        load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY;
        load.mDesc.mStartState = RESOURCE_STATE_UNORDERED_ACCESS;
        load.mDesc.pName = "TVB2 bins";
        addResource(&load, nullptr);
        if (!HasNativeBuffer(bins) || bins->mSize < load.mDesc.mSize)
        {
            if (bins != nullptr)
            {
                removeResource(bins);
            }
            return Reject(RendererError::kInvalidState);
        }
        if (Bins != nullptr)
        {
            removeResource(Bins);
        }
        Bins = bins;
        BinWords = static_cast<unsigned>(words);
    }
    SceneFrame frame{};
    frame.WorldToClip = scene.View.WorldToClip;
    frame.Extent = {width, height, columns, static_cast<unsigned>(triangles)};
    // 同一记录位置索引三个 raw SRV 数组。各 MeshId 的文件索引和顶点均从各自缓冲起点寻址。
    std::array<std::vector<Buffer*>, 3> buffers;
    std::vector<Texture*> textures;
    for (const auto id : scene.Materials)
    {
        auto* texture = resources.FindTexture(id);
        if (texture == nullptr)
        {
            return Reject(RendererError::kInvalidReference);
        }
        textures.push_back(texture);
    }
    // Prepare 之前已等待上一帧的命令 Fence，可以复用所有分块的映射内存。
    const std::span<std::byte> batchBytes{static_cast<std::byte*>(FilterBatches->pCpuMappedAddress),
                                          FilterBatches->mSize};
    unsigned groups = 0;
    unsigned i = 0;
    for (const auto& record : scene.Records)
    {
        const auto mesh = resources.FindMesh(record.Mesh);
        if (!mesh || record.MaterialIndex >= textures.size())
        {
            return Reject(RendererError::kInvalidReference);
        }
#ifdef VULKAN
        if (const auto valid = CheckVulkanMeshStorageRange(kBackend, storageRange, mesh->Indices->mSize,
                                                           mesh->Positions->mSize, mesh->Texcoords->mSize);
            !valid)
        {
            return valid;
        }
#endif
        frame.Records.at(i) = {
            .World = record.World,
            .Address = {record.Range.FirstIndex, record.Range.VertexOffset, record.MaterialIndex, 0},
        };
        buffers.at(0).push_back(mesh->Indices);
        buffers.at(1).push_back(mesh->Positions);
        buffers.at(2).push_back(mesh->Texcoords);
        const auto faces = record.Range.IndexCount / 3U;
        for (unsigned first = 0; first < faces; first += kSceneFilterGroupSize)
        {
            // BuildSceneDrawData 已验证分组总数。批次中的索引偏移相对于当前 Range。
            FilterBatchData batch{};
            batch.meshIndex = i;
            batch.indexOffset = first * 3U;
            batch.faceCount = std::min(kSceneFilterGroupSize, faces - first);
            const auto chunk = static_cast<std::size_t>(groups / kSceneFilterGroupsPerChunk);
            const auto offset = (chunk * FilterChunkStride) + ((groups % kSceneFilterGroupsPerChunk) * sizeof(batch));
            std::memcpy(batchBytes.subspan(offset, sizeof(batch)).data(), &batch, sizeof(batch));
            ++groups;
        }
        ++i;
    }
    FilterGroupCount = groups;
    std::memcpy(Uniform->pCpuMappedAddress, &frame, sizeof(frame));
    if (!scene.Records.empty())
    {
#ifdef VULKAN
        // Forge 创建常规 descriptor set；每个静态声明的数组元素都填入有效描述符。
        for (auto& stream : buffers)
        {
            stream.resize(kSceneBatchCapacity, stream.front());
        }
        textures.resize(kSceneBatchCapacity, textures.front());
#endif
        std::array<DescriptorData, 4> data{};
        for (unsigned stream = 0; stream < buffers.size(); ++stream)
        {
            data.at(stream).mIndex = stream;
            data.at(stream).mCount = static_cast<unsigned>(buffers.at(stream).size());
            // 前三项均为 raw Buffer 描述符。
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
            data.at(stream).ppBuffers = buffers.at(stream).data();
        }
        data.at(3).mIndex = SRT_RES_IDX(SceneVisibilitySrt, Persistent, gTextures);
        data.at(3).mCount = static_cast<unsigned>(textures.size());
        // 第四项为采样纹理数组。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
        data.at(3).ppTextures = textures.data();
        updateDescriptorSet(&device, 0, Persistent, 4, data.data());
    }
    DescriptorData uniform{};
    uniform.mIndex = SRT_RES_IDX(SceneVisibilitySrt, PerFrame, gFrame);
    // PerFrame 的描述符是常量缓冲。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    uniform.ppBuffers = &Uniform;
    updateDescriptorSet(&device, 0, PerFrame, 1, &uniform);
    std::array<DescriptorData, 2> outputs{};
    outputs.at(0).mIndex = SRT_RES_IDX(SceneVisibilitySrt, PerDraw, gBins);
    // PerDraw 的两个描述符均为可写 Buffer。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    outputs.at(0).ppBuffers = &Bins;
    outputs.at(1).mIndex = SRT_RES_IDX(SceneVisibilitySrt, PerDraw, gVisibility);
    // 可见性数据通过 64 位 Buffer 写入。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    outputs.at(1).ppBuffers = &Pixels;
    updateDescriptorSet(&device, 0, PerDraw, 2, outputs.data());
    return {};
}
void ForgeVisibilityBuffer2::ReadTiming(Renderer& device, Queue& queue) noexcept
{
#if defined(DIRECT3D12) || defined(VULKAN)
    if (!std::exchange(Measuring, false) || !Timing)
    {
        return;
    }
    const auto width = Timing->Width;
    const auto height = Timing->Height;
    std::array<GpuTimeRange, kQueryCount> ranges{};
    for (unsigned i = 0; i < ranges.size(); ++i)
    {
        QueryData query{};
        getQueryData(&device, Timestamps, i, &query);
        // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
        if (!query.mValid || query.mEndTimestamp <= query.mBeginTimestamp)
        {
            return;
        }
        ranges.at(i) = {.Start = query.mBeginTimestamp, .End = query.mEndTimestamp};
        // NOLINTEND(cppcoreguidelines-pro-type-union-access)
    }
    if (!ranges.at(kFrameQuery).Includes(ranges.at(kVisibilityQuery)))
    {
        return;
    }
    for (unsigned i = 0; i < ranges.size(); ++i)
    {
        TotalTicks.at(i) += ranges.at(i).End - ranges.at(i).Start;
    }
    if (++TimingSamples == kTimingSamples)
    {
        double frequency{};
        getTimestampFrequency(&queue, &frequency);
        if (std::isfinite(frequency) && frequency > 0)
        {
            const double milliseconds = 1000 / (frequency * kTimingSamples);
            const auto& gpu = device.pGpu->mGpuVendorPreset;
#ifdef VULKAN
            const auto driver = device.pGpu->mVk.mGpuProperties.properties.driverVersion;
#else
            const auto driver = 0U;
#endif
            LOGF(LogLevel::eINFO,
                 "TVB2 GPU mean size=%ux%u quality=TVB2-1x samples=%u frequency_hz=%.3f visibility_ms=%.6f "
                 "frame_ms=%.6f visibility_ticks=%llu frame_ticks=%llu vendor=%04x device=%04x driver_raw=%u driver=%s "
                 "gpu=%s",
                 width, height, TimingSamples, frequency,
                 static_cast<double>(TotalTicks.at(kVisibilityQuery)) * milliseconds,
                 static_cast<double>(TotalTicks.at(kFrameQuery)) * milliseconds,
                 static_cast<unsigned long long>(TotalTicks.at(kVisibilityQuery)),
                 static_cast<unsigned long long>(TotalTicks.at(kFrameQuery)), gpu.mVendorId, gpu.mModelId, driver,
                 gpu.mGpuDriverVersion[0] != '\0' ? std::data(gpu.mGpuDriverVersion) : "unavailable",
                 std::data(gpu.mGpuName));
        }
    }
#else
    static_cast<void>(device);
    static_cast<void>(queue);
#endif
}

void ForgeVisibilityBuffer2::ResetTiming() noexcept
{
    TotalTicks = {};
    WarmupFrames = TimingSamples = 0;
    Timing.reset();
}

void ForgeVisibilityBuffer2::BeginFrame(Cmd* cmd, const RenderTarget& target, const SceneDrawData* scene,
                                        LinearColor clear) noexcept
{
    if (Timestamps == nullptr || TimingSamples == kTimingSamples)
    {
        return;
    }
    if (scene == nullptr || scene->Records.empty())
    {
        if (Timing)
        {
            ResetTiming();
        }
        return;
    }
    const TimingConfiguration configuration{
        .Scene = scene->Scene,
        .Revision = scene->Revision,
        .WorldToClip = scene->View.WorldToClip.Elements,
        .Clear = {clear.R, clear.G, clear.B, clear.A},
        .Width = target.mWidth,
        .Height = target.mHeight,
    };
    if (Timing != configuration)
    {
        ResetTiming();
        Timing = configuration;
    }
    if (WarmupFrames < kWarmupFrames)
    {
        ++WarmupFrames;
        return;
    }
    Measuring = true;
    QueryDesc query{.mIndex = kFrameQuery};
    cmdResetQuery(cmd, Timestamps, 0, kQueryCount);
    cmdBeginQuery(cmd, Timestamps, &query);
}

void ForgeVisibilityBuffer2::EndFrame(Cmd* cmd) noexcept
{
    if (Measuring)
    {
        QueryDesc query{.mIndex = kFrameQuery};
        cmdEndQuery(cmd, Timestamps, &query);
        cmdResolveQuery(cmd, Timestamps, 0, kQueryCount);
    }
}

void ForgeVisibilityBuffer2::Record(Cmd* cmd, RenderTarget* target, LinearColor clear) noexcept
{
    const unsigned width = target->mWidth;
    const unsigned height = target->mHeight;
    QueryDesc visibility{.mIndex = kVisibilityQuery};
    if (Measuring)
    {
        cmdBeginQuery(cmd, Timestamps, &visibility);
    }
    const auto begin = [&](const char* label) { cmdBeginDebugMarker(cmd, 0.2F, 0.6F, 0.8F, label); };
    const auto end = [&] { cmdEndDebugMarker(cmd); };
    const auto bind = [&](Stage stage)
    {
        cmdBindPipeline(cmd, Pipelines.at(std::to_underlying(stage)));
        cmdBindDescriptorSet(cmd, 0, Persistent);
        cmdBindDescriptorSet(cmd, 0, PerFrame);
        cmdBindDescriptorSet(cmd, 0, PerDraw);
    };
    begin("TVB2 clear and filter");
    bind(kClear);
    cmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    Barrier(cmd, Pixels);
    bind(kBins);
    cmdDispatch(cmd, 1, 1, 1);
    Barrier(cmd, Bins);
    bind(kFilter);
    for (unsigned first = 0; first < FilterGroupCount; first += kSceneFilterGroupsPerChunk)
    {
        cmdBindDescriptorSet(cmd, first / kSceneFilterGroupsPerChunk, PerBatch);
        cmdDispatch(cmd, std::min(kSceneFilterGroupsPerChunk, FilterGroupCount - first), 1, 1);
    }
    Barrier(cmd, Bins);
    Barrier(cmd, Pixels);
    end();
    begin("TVB2 bin raster");
    bind(kRaster);
    // 每个三角分给四组，分别覆盖一个子 bin 的扫描行；超过 64 个三角时按组数继续遍历。
    cmdDispatch(cmd, (width + kBinSize - 1) / kBinSize, (height + kBinSize - 1) / kBinSize, 4U * RasterChunks);
    Barrier(cmd, Pixels);
    end();
    begin("TVB2 depth conversion");
    BindRenderTargetsDesc targets{};
    targets.mDepthStencil.pDepthStencil = Depth;
    targets.mDepthStencil.mLoadAction = LOAD_ACTION_CLEAR;
    targets.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    cmdBindRenderTargets(cmd, &targets);
    cmdSetViewport(cmd, 0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1);
    cmdSetScissor(cmd, 0, 0, width, height);
    bind(kDepth);
    cmdDraw(cmd, 3, 0);
    cmdBindRenderTargets(cmd, nullptr);
    end();
    if (Measuring)
    {
        cmdEndQuery(cmd, Timestamps, &visibility);
    }
    begin("TVB2 shade");
    targets = {};
    targets.mDepthStencil.pDepthStencil = Depth;
    targets.mDepthStencil.mLoadAction = LOAD_ACTION_LOAD;
    targets.mDepthStencil.mStoreAction = STORE_ACTION_STORE;
    targets.mRenderTargetCount = 1;
    auto& output = targets.mRenderTargets[0];
    output.pRenderTarget = target;
    output.mLoadAction = LOAD_ACTION_CLEAR;
    output.mStoreAction = STORE_ACTION_STORE;
    output.mOverrideClearValue = 1;
    output.mClearValue = {.r = clear.R, .g = clear.G, .b = clear.B, .a = clear.A};
    cmdBindRenderTargets(cmd, &targets);
    bind(kShade);
    cmdDraw(cmd, 3, 0);
    cmdBindRenderTargets(cmd, nullptr);
    end();
}
void ForgeVisibilityBuffer2::Close(Renderer& device) noexcept
{
    if (Timestamps != nullptr)
    {
        auto* pool = std::exchange(Timestamps, nullptr);
#ifdef DIRECT3D12
        // exitQueryPool 可释放空 heap，但会将 readback 无条件传给 removeBuffer。
        if (pool->mDx.pReadbackBuffer == nullptr)
        {
            if (pool->mDx.pQueryHeap != nullptr)
            {
                pool->mDx.pQueryHeap->Release();
            }
            tf_free(pool);
        }
        else
#endif
        {
            exitQueryPool(&device, pool);
        }
    }
    for (auto* ptr : {&Persistent, &PerFrame, &PerBatch, &PerDraw})
    {
        if ((*ptr) != nullptr)
        {
            removeDescriptorSet(&device, std::exchange(*ptr, nullptr));
        }
    }
    for (auto& ptr : Pipelines)
    {
        if (ptr != nullptr)
        {
            removePipeline(&device, std::exchange(ptr, nullptr));
        }
    }
    for (auto& ptr : Shaders)
    {
        if (ptr != nullptr)
        {
            removeShader(&device, std::exchange(ptr, nullptr));
        }
    }
    if (Depth != nullptr)
    {
        removeRenderTarget(&device, std::exchange(Depth, nullptr));
    }
    for (auto* ptr : {&Bins, &Pixels, &Uniform, &FilterBatches})
    {
        if (*ptr != nullptr)
        {
            removeResource(std::exchange(*ptr, nullptr));
        }
    }
    BinWords = 0;
    FilterGroupCount = 0;
    ResetTiming();
    Measuring = false;
}
} // namespace pg::renderer::detail
