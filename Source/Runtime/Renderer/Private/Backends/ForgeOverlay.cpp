#include "ForgeOverlay.h"
#include "ForgeOverlayUpload.h"

#include <Error.h>
#include <OverlayDraw.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <Common_3/Resources/ResourceLoader/Interfaces/IResourceLoader.h>
#include <Common_3/Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_base.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <utility>
#include <vector>

#ifdef VULKAN
#include <Common_3/Graphics/FSL/vulkan_srt.h>
#elifdef METAL
#include <Common_3/Graphics/FSL/metal_srt.h>
#else
#include <Common_3/Graphics/FSL/d3d12_srt.h>
#endif
#include <Common_3/Graphics/FSL/defaults.h>
#include <Editor/Overlay.srt.h>

#ifdef Status
#undef Status
#endif

#ifdef METAL
// 与 Metal 的 addTexture 配对，避免图集销毁依赖 ResourceLoader 的状态。
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" void removeTexture(Renderer* renderer, Texture* texture);
#else
// 与当前 Forge ResourceLoader 的私有拷贝入口保持相同布局。
// NOLINTBEGIN(readability-identifier-naming)
// NOLINTNEXTLINE(misc-use-internal-linkage)
struct SubresourceDataDesc
{
    std::uint64_t mSrcOffset;
    std::uint32_t mMipLevel;
    std::uint32_t mArrayLayer;
#ifdef VULKAN
    std::uint32_t mRowPitch;
    std::uint32_t mSlicePitch;
#endif
};

extern "C" void cmdUpdateSubresource(Cmd* command, Texture* image, Buffer* upload, const SubresourceDataDesc* desc);
// NOLINTEND(readability-identifier-naming)
#endif

namespace pg::renderer::detail
{
namespace
{
constexpr std::uint32_t kVertexStride = sizeof(OverlayVertex);
constexpr auto kAtlasFormat = TinyImageFormat_R8G8B8A8_UNORM;

[[nodiscard]] std::unexpected<Error> Failure(RendererError cause = RendererError::kNativeFailure) noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kSubmit, cause));
}

[[nodiscard]] bool EnsureBuffer(Buffer*& buffer, std::uint64_t size, DescriptorType descriptors) noexcept
{
    if (size == 0 || (buffer != nullptr && buffer->mSize >= size && buffer->pCpuMappedAddress != nullptr))
    {
        return true;
    }
    if (size > kMaxOverlayBufferBytes)
    {
        return false;
    }
    if (buffer != nullptr)
    {
        removeResource(std::exchange(buffer, nullptr));
    }
    BufferLoadDesc load{};
    load.ppBuffer = &buffer;
    load.mDesc.mSize = size;
    load.mDesc.pName = "Editor overlay";
    load.mDesc.mMemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU;
    load.mDesc.mFlags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT;
    load.mDesc.mStartState = RESOURCE_STATE_GENERIC_READ;
    load.mDesc.mDescriptors = descriptors;
#ifdef METAL
    load.mDesc.mAlignment = kOverlayPixelBytes;
#endif
    addResource(&load, nullptr);
    return buffer != nullptr && buffer->pCpuMappedAddress != nullptr;
}

void TransitionAtlas(Cmd& command, Texture& image, ResourceState from, ResourceState to) noexcept
{
    TextureBarrier barrier{};
    barrier.pTexture = &image;
    barrier.mCurrentState = from;
    barrier.mNewState = to;
    cmdResourceBarrier(&command, 0, nullptr, 1, &barrier, 0, nullptr);
}

#ifndef METAL
void CopyFullAtlas(Cmd& command, Texture& image, Buffer& upload, const CopyRect& copy) noexcept
{
    const SubresourceDataDesc desc{
        .mSrcOffset = copy.Offset,
        .mMipLevel = 0,
        .mArrayLayer = 0,
#ifdef VULKAN
        .mRowPitch = copy.RowPitch,
        .mSlicePitch = copy.End - copy.Offset,
#endif
    };
    cmdUpdateSubresource(&command, &image, &upload, &desc);
}
#endif
} // namespace

Status ForgeOverlay::OpenPipeline(Renderer& device, const RenderTarget& target) noexcept
{
    if (Program == nullptr)
    {
        ShaderLoadDesc shader{};
        shader.mVert.pFileName = "Overlay.vert";
        shader.mFrag.pFileName = "Overlay.frag";
        addShader(&device, &shader, &Program);
        if (Program == nullptr)
        {
            return Failure(RendererError::kShaderUnavailable);
        }
    }

    VertexLayout layout{};
    layout.mBindingCount = 1;
    layout.mBindings[0].mStride = kVertexStride;
    layout.mAttribCount = 3;
    auto& position = layout.mAttribs[0];
    position.mSemantic = SEMANTIC_POSITION;
    position.mFormat = TinyImageFormat_R32G32_SFLOAT;
    position.mOffset = offsetof(OverlayVertex, X);
    auto& uv = layout.mAttribs[1];
    uv.mSemantic = SEMANTIC_TEXCOORD0;
    uv.mFormat = TinyImageFormat_R32G32_SFLOAT;
    uv.mLocation = 1;
    uv.mOffset = offsetof(OverlayVertex, U);
    auto& color = layout.mAttribs[2];
    color.mSemantic = SEMANTIC_COLOR;
    color.mFormat = kAtlasFormat;
    color.mLocation = 2;
    color.mOffset = offsetof(OverlayVertex, Color);
    BlendStateDesc blend{
        .mSrcFactors = {BC_SRC_ALPHA},
        .mDstFactors = {BC_ONE_MINUS_SRC_ALPHA},
        .mSrcAlphaFactors = {BC_ONE},
        .mDstAlphaFactors = {BC_ONE_MINUS_SRC_ALPHA},
        .mBlendModes = {BM_ADD},
        .mBlendAlphaModes = {BM_ADD},
        .mColorWriteMasks = {COLOR_MASK_ALL},
        .mRenderTargetMask = BLEND_STATE_TARGET_0,
        .mAlphaToCoverage = false,
        .mIndependentBlend = false,
    };
    RasterizerStateDesc rasterizer{};
    rasterizer.mCullMode = CULL_MODE_NONE;
    rasterizer.mScissor = true;
    auto format = target.mFormat;
    // Forge 的枚举没有零值 SampleCount，随后使用颜色附件的采样数。
    GraphicsPipelineDesc graphics{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    graphics.pShaderProgram = Program;
    graphics.pVertexLayout = &layout;
    graphics.pBlendState = &blend;
    graphics.pRasterizerState = &rasterizer;
    graphics.pColorFormats = &format;
    graphics.mRenderTargetCount = 1;
    graphics.mSampleCount = target.mSampleCount;
    graphics.mSampleQuality = target.mSampleQuality;
    graphics.mDepthStencilFormat = TinyImageFormat_UNDEFINED;
    graphics.mPrimitiveTopo = PRIMITIVE_TOPO_TRI_LIST;

    PipelineDesc pipeline{};
    // Forge 的图形描述符位于 union，mType 必须与选中的成员一致。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    pipeline.mGraphicsDesc = graphics;
    pipeline.pName = "Editor overlay";
    pipeline.mType = PIPELINE_TYPE_GRAPHICS;
#ifdef VULKAN
    std::array<const DescriptorSetLayoutDesc*, SET_PerDraw + 1> layouts{};
    layouts.at(SET_Persistent) = &gStaticSamplerLayout;
    layouts.at(SET_PerDraw) = SRT_LAYOUT_DESC(EditorOverlaySrt, PerDraw); // NOLINT(misc-include-cleaner)
    pipeline.pLayouts = layouts.data();
    pipeline.mLayoutCount = static_cast<std::uint32_t>(layouts.size());
#endif
    addPipeline(&device, &pipeline, &ProgramPipeline);
    // Forge 在原生创建失败时可能仍返回包装对象。
    if (ProgramPipeline != nullptr && HasNativePipeline(*ProgramPipeline))
    {
        return {};
    }
#ifdef METAL
    if (ProgramPipeline != nullptr)
    {
        removePipeline(&device, std::exchange(ProgramPipeline, nullptr));
    }
#endif
    return Failure();
}

Status ForgeOverlay::PrepareGeometry(Renderer& device, const RenderTarget& target, const OverlayDraw& draw) noexcept
{
    if (draw.Ranges.empty())
    {
        return {};
    }
    if (!EnsureBuffer(Vertices, draw.Vertices.size_bytes(), DESCRIPTOR_TYPE_VERTEX_BUFFER) ||
        !EnsureBuffer(Indices, draw.Indices.size_bytes(), DESCRIPTOR_TYPE_INDEX_BUFFER))
    {
        return Failure();
    }

    // 像素到裁剪空间的正交变换，像素原点位于左上角。
    const auto scaleX = 2.0F / static_cast<float>(target.mWidth);
    const auto scaleY = -2.0F / static_cast<float>(target.mHeight);
    const std::span mapped{static_cast<std::byte*>(Vertices->pCpuMappedAddress), draw.Vertices.size_bytes()};
    std::size_t offset{};
    for (auto vertex : draw.Vertices)
    {
        vertex.X = (vertex.X * scaleX) - 1.0F;
        vertex.Y = (vertex.Y * scaleY) + 1.0F;
        std::memcpy(mapped.subspan(offset, sizeof(vertex)).data(), &vertex, sizeof(vertex));
        offset += sizeof(vertex);
    }
    std::memcpy(Indices->pCpuMappedAddress, draw.Indices.data(), draw.Indices.size_bytes());
    const auto flushed = FlushBuffer(device, *Vertices, draw.Vertices.size_bytes());
    return flushed ? FlushBuffer(device, *Indices, draw.Indices.size_bytes()) : flushed;
}

Status ForgeOverlay::PrepareAtlas(Renderer& device, const OverlayDraw& draw) noexcept
{
    struct AtlasUpload
    {
        CopyRect Destination;
        std::size_t SourcePitch;
        std::span<const std::byte> Pixels;
    };
    std::vector<AtlasUpload> uploads;
    uploads.reserve(draw.AtlasUpdates.size());
    std::uint32_t totalBytes{};
    const auto alignment = UploadAlignment();
    for (const auto& request : draw.AtlasUpdates)
    {
        auto& change = Pending[request.Texture];
        const auto& region = request.Region;
        switch (request.Kind)
        {
        case OverlayAtlasUpdateKind::kCreate:
            change.Size = {.Width = region.Width, .Height = region.Height};
            break;
        case OverlayAtlasUpdateKind::kUpdate:
            if (change.Size.Width == 0)
            {
                const auto& image = *Textures.at(request.Texture).Image;
                change.Size = {.Width = image.mWidth, .Height = image.mHeight};
            }
            break;
        case OverlayAtlasUpdateKind::kDestroy:
            change = {};
            continue;
        }
        const auto destination = PlanOverlayCopy(change.Size, region, totalBytes, alignment);
        if (!destination)
        {
            return Failure(RendererError::kTextureExtentUnsupported);
        }
        totalBytes = destination->End;
        change.Copies.push_back(*destination);
        uploads.push_back({.Destination = *destination, .SourcePitch = request.RowPitch, .Pixels = request.Pixels});
    }
    if (!EnsureBuffer(Upload, totalBytes, DESCRIPTOR_TYPE_UNDEFINED))
    {
        return Failure(RendererError::kAssetUploadFailed);
    }

    if (!uploads.empty())
    {
        const std::span upload{static_cast<std::byte*>(Upload->pCpuMappedAddress), totalBytes};
        for (const auto& [copy, sourcePitch, pixels] : uploads)
        {
            if (!WriteOverlayCopy(upload, copy, sourcePitch, pixels))
            {
                return Failure(RendererError::kInvalidAsset);
            }
        }
        if (const auto flushed = FlushBuffer(device, *Upload, totalBytes); !flushed)
        {
            return flushed;
        }
    }
    for (auto& entry : Pending)
    {
        auto& change = entry.second;
        if (change.Size.Width == 0)
        {
            continue;
        }
        // Forge 的枚举没有零值 SampleCount，图集固定为单采样。
        TextureDesc desc{}; // NOLINT(bugprone-invalid-enum-default-initialization)
        desc.pName = "Editor overlay atlas";
        desc.mFlags = TEXTURE_CREATION_FLAG_FORCE_2D;
        desc.mWidth = change.Size.Width;
        desc.mHeight = change.Size.Height;
        desc.mDepth = 1;
        desc.mArraySize = 1;
        desc.mMipLevels = 1;
        desc.mSampleCount = SAMPLE_COUNT_1;
        desc.mFormat = kAtlasFormat;
        desc.mStartState = RESOURCE_STATE_COPY_DEST;
        desc.mDescriptors = DESCRIPTOR_TYPE_TEXTURE;
        auto& [image, descriptors] = change.Replacement;
        if (!CreateAtlasImage(device, desc, image))
        {
            return Failure(RendererError::kAssetUploadFailed);
        }
        const DescriptorSetDesc set = SRT_SET_DESC(EditorOverlaySrt, PerDraw, 1, 0);
        addDescriptorSet(&device, &set, &descriptors);
        if (descriptors == nullptr)
        {
            return Failure(RendererError::kAssetUploadFailed);
        }
        DescriptorData binding{};
        binding.mIndex = SRT_RES_IDX(EditorOverlaySrt, PerDraw, gOverlayAtlas);
        binding.ppTextures = &image; // NOLINT(cppcoreguidelines-pro-type-union-access)
        updateDescriptorSet(&device, 0, descriptors, 1, &binding);
    }
    return {};
}

Status ForgeOverlay::Prepare(Renderer& device, const RenderTarget& target, const OverlayDraw& draw) noexcept
{
    ClearTransient(device);
    const auto geometry = PrepareGeometry(device, target, draw);
    const auto prepared = geometry ? PrepareAtlas(device, draw) : geometry;
    if (!prepared)
    {
        // 本次准备失败，暂存图集尚未交给 GPU，可以立即回收。
        ClearTransient(device);
    }
    return prepared;
}

const ForgeOverlay::Atlas* ForgeOverlay::FindPublishedAtlas(OverlayTextureId id) const noexcept
{
    const auto entry = Textures.find(id);
    return entry != Textures.end() ? &entry->second : nullptr;
}

const ForgeOverlay::Atlas& ForgeOverlay::AtlasForDraw(OverlayTextureId id) const noexcept
{
    const auto staged = Pending.find(id);
    return staged != Pending.end() ? staged->second.Replacement : Textures.at(id);
}

Status ForgeOverlay::RecordUploads(Cmd& command) const noexcept
{
    for (const auto& [id, change] : Pending)
    {
        auto* const image = change.Replacement.Image;
        if (image == nullptr)
        {
            continue;
        }
        BeginAtlasUpload(command, *image);
#ifdef METAL
        if (command.pBlitEncoder == nil)
        {
            return Failure(RendererError::kAssetUploadFailed);
        }
#endif
        // 局部更新先保留旧图集的像素，已发布图集在本次上传中保持可读。
        const auto* current = FindPublishedAtlas(id);
        bool copied = current != nullptr && !change.Copies.front().Covers(change.Size);
        if (copied)
        {
            auto* const previous = current->Image;
            TransitionAtlas(command, *previous, RESOURCE_STATE_SHADER_RESOURCE, RESOURCE_STATE_COPY_SOURCE);
            CopyAtlasImage(command, *image, *previous);
            TransitionAtlas(command, *previous, RESOURCE_STATE_COPY_SOURCE, RESOURCE_STATE_SHADER_RESOURCE);
        }
        for (const auto& copy : change.Copies)
        {
            if (copied)
            {
                OrderAtlasCopies(command, *image);
            }
#ifndef METAL
            if (copy.Covers(change.Size))
            {
                CopyFullAtlas(command, *image, *Upload, copy);
            }
            else
#endif
            {
                CopyAtlasRect(command, *image, *Upload, copy);
            }
            copied = true;
        }
        TransitionAtlas(command, *image, RESOURCE_STATE_COPY_DEST, RESOURCE_STATE_SHADER_RESOURCE);
    }
    return {};
}

void ForgeOverlay::RecordDraw(Cmd& command, RenderTarget& target, const OverlayDraw& draw) const noexcept
{
    if (draw.Ranges.empty())
    {
        return;
    }
    BindRenderTargetsDesc bind{};
    bind.mRenderTargetCount = 1;
    bind.mRenderTargets[0].pRenderTarget = &target;
    bind.mRenderTargets[0].mLoadAction = LOAD_ACTION_LOAD;
    bind.mRenderTargets[0].mStoreAction = STORE_ACTION_STORE;
    cmdBindRenderTargets(&command, &bind);
    cmdSetViewport(&command, 0, 0, static_cast<float>(target.mWidth), static_cast<float>(target.mHeight), 0, 1);
    cmdBindPipeline(&command, ProgramPipeline);
    auto* vertexBuffer = Vertices;
    cmdBindVertexBuffer(&command, 1, &vertexBuffer, &kVertexStride, nullptr);
    cmdBindIndexBuffer(&command, Indices, INDEX_TYPE_UINT32, 0);
    for (const auto& range : draw.Ranges)
    {
        const auto& [x, y, width, height] = range.Clip;
        cmdBindDescriptorSet(&command, 0, AtlasForDraw(range.Texture).Descriptors);
        cmdSetScissor(&command, x, y, width, height);
        cmdDrawIndexed(&command, range.IndexCount, range.FirstIndex, range.BaseVertex);
    }
    cmdBindRenderTargets(&command, nullptr);
}

void ForgeOverlay::Publish() noexcept
{
    for (auto& [id, change] : Pending)
    {
        const auto previous = Textures.find(id);
        if (previous != Textures.end())
        {
            Retired.push_back(previous->second);
            Textures.erase(previous);
        }
        if (change.Replacement.Image != nullptr)
        {
            Textures.emplace(id, std::exchange(change.Replacement, {}));
        }
    }
    Pending.clear();
}

void ForgeOverlay::ReleaseAtlas(Renderer& device, Atlas atlas) noexcept
{
    if (atlas.Descriptors != nullptr)
    {
        removeDescriptorSet(&device, atlas.Descriptors);
    }
    if (atlas.Image != nullptr)
    {
#ifdef METAL
        removeTexture(&device, atlas.Image);
#else
        removeResource(atlas.Image);
#endif
    }
}

void ForgeOverlay::ClearTransient(Renderer& device) noexcept
{
    for (const auto& entry : Pending)
    {
        ReleaseAtlas(device, entry.second.Replacement);
    }
    Pending.clear();
    for (const auto& atlas : Retired)
    {
        ReleaseAtlas(device, atlas);
    }
    Retired.clear();
}

void ForgeOverlay::RetireSurface(Renderer& device) noexcept
{
    ClearTransient(device);
    if (ProgramPipeline != nullptr)
    {
        removePipeline(&device, std::exchange(ProgramPipeline, nullptr));
    }
}

void ForgeOverlay::Close(Renderer& device) noexcept
{
    RetireSurface(device);
    for (const auto& entry : Textures)
    {
        ReleaseAtlas(device, entry.second);
    }
    Textures.clear();
    for (auto* buffer : {Vertices, Indices, Upload})
    {
        if (buffer != nullptr)
        {
            removeResource(buffer);
        }
    }
    Vertices = Indices = Upload = nullptr;
    if (Program != nullptr)
    {
        removeShader(&device, std::exchange(Program, nullptr));
    }
}
} // namespace pg::renderer::detail
