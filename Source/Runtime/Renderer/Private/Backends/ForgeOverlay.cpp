#include "ForgeOverlay.h"

#include <Error.h>
#include <OverlayDraw.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/Direct3d12Agility/include/d3d12.h>
#include <Common_3/Resources/ResourceLoader/Interfaces/IResourceLoader.h>
#include <Common_3/Resources/ResourceLoader/ThirdParty/OpenSource/tinyimageformat/tinyimageformat_base.h>
#include <dxgiformat.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include <Common_3/Graphics/FSL/d3d12_srt.h>
#include <Common_3/Graphics/FSL/defaults.h>
#include <Editor/Overlay.srt.h>

#ifdef Status
#undef Status
#endif

namespace pg::renderer::detail
{
namespace
{
constexpr std::uint32_t kVertexStride = sizeof(OverlayVertex);
constexpr std::uint32_t kPixelBytes = 4;
constexpr auto kAtlasFormat = TinyImageFormat_R8G8B8A8_UNORM;
constexpr auto kMaxBufferBytes = std::numeric_limits<std::uint32_t>::max();

[[nodiscard]] std::unexpected<Error> Failure(RendererError cause = RendererError::kNativeFailure) noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kSubmit, cause));
}

[[nodiscard]] bool EnsureBuffer(Buffer*& buffer, std::uint64_t size, DescriptorType descriptors) noexcept
{
    if (size == 0 || (buffer != nullptr && buffer->mSize >= size))
    {
        return true;
    }
    if (size > kMaxBufferBytes)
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
    addResource(&load, nullptr);
    return buffer != nullptr && buffer->pCpuMappedAddress != nullptr;
}

[[nodiscard]] constexpr std::uint64_t AlignUp(std::uint64_t value, std::uint32_t alignment) noexcept
{
    return (value + alignment - 1) / alignment * alignment;
}

[[nodiscard]] D3D12_TEXTURE_COPY_LOCATION Subresource(const Texture& image) noexcept
{
    // Forge 的 Windows 纹理原生资源位于 mDx。
    return {
        .pResource = image.mDx.pResource, // NOLINT(cppcoreguidelines-pro-type-union-access)
        .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
        .SubresourceIndex = 0,
    };
}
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
    const PipelineDesc pipeline{
        .mGraphicsDesc = graphics,
        .pCache = nullptr,
        .pPipelineExtensions = nullptr,
        .pName = "Editor overlay",
        .mType = PIPELINE_TYPE_GRAPHICS,
        .mExtensionCount = 0,
    };
    addPipeline(&device, &pipeline, &ProgramPipeline);
    // Forge 在原生创建失败时可能仍返回包装对象。
    return ProgramPipeline != nullptr &&
                   ProgramPipeline->mDx.pPipelineState != nullptr // NOLINT(cppcoreguidelines-pro-type-union-access)
               ? Status{}
               : Failure();
}

Status ForgeOverlay::PrepareGeometry(const RenderTarget& target, const OverlayDraw& draw) noexcept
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
    return {};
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
    std::uint64_t totalBytes{};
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
        const auto rowBytes = static_cast<std::uint64_t>(region.Width) * kPixelBytes;
        const auto pitch = static_cast<std::uint32_t>(AlignUp(rowBytes, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT));
        const auto offset = AlignUp(totalBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        totalBytes = offset + (static_cast<std::uint64_t>(pitch) * region.Height);
        if (totalBytes > kMaxBufferBytes)
        {
            return Failure(RendererError::kTextureExtentUnsupported);
        }
        const CopyRect destination{.Region = region, .RowPitch = pitch, .Offset = offset};
        change.Copies.push_back(destination);
        uploads.push_back({.Destination = destination, .SourcePitch = request.RowPitch, .Pixels = request.Pixels});
    }
    if (!EnsureBuffer(Upload, totalBytes, DESCRIPTOR_TYPE_UNDEFINED))
    {
        return Failure(RendererError::kAssetUploadFailed);
    }

    if (!uploads.empty())
    {
        const std::span upload{static_cast<std::byte*>(Upload->pCpuMappedAddress),
                               static_cast<std::size_t>(totalBytes)};
        // 源像素可按整张图集的步长排列。GPU 拷贝使用对齐后的步长。
        for (const auto& [copy, sourcePitch, pixels] : uploads)
        {
            const auto rowBytes = copy.Region.Width * kPixelBytes;
            for (std::size_t row = 0; row < copy.Region.Height; ++row)
            {
                const auto source = pixels.subspan(row * sourcePitch, rowBytes);
                const auto destination = upload.subspan(copy.Offset + (row * copy.RowPitch), rowBytes);
                std::memcpy(destination.data(), source.data(), rowBytes);
            }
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
        TextureLoadDesc load{};
        load.ppTexture = &image;
        load.pDesc = &desc; // NOLINT(cppcoreguidelines-pro-type-union-access)
        addResource(&load, nullptr);
        if (image == nullptr || image->mDx.pResource == nullptr) // NOLINT(cppcoreguidelines-pro-type-union-access)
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
    const auto geometry = PrepareGeometry(target, draw);
    return geometry ? PrepareAtlas(device, draw) : geometry;
}

void ForgeOverlay::RecordUploads(Cmd& command) const noexcept
{
    for (const auto& [id, change] : Pending)
    {
        auto* const image = change.Replacement.Image;
        if (image == nullptr)
        {
            continue;
        }
        const auto dest = Subresource(*image);
        // 在同一命令中保留旧图集的未修改像素。新版本只在呈现成功后发布。
        const auto current = Textures.find(id);
        if (current != Textures.end())
        {
            auto* const previous = current->second.Image;
            TextureBarrier copy{};
            copy.pTexture = previous;
            copy.mCurrentState = RESOURCE_STATE_SHADER_RESOURCE;
            copy.mNewState = RESOURCE_STATE_COPY_SOURCE;
            cmdResourceBarrier(&command, 0, nullptr, 1, &copy, 0, nullptr);
            command.mDx.pCmdList->CopyResource(dest.pResource, Subresource(*previous).pResource);
            std::swap(copy.mCurrentState, copy.mNewState);
            cmdResourceBarrier(&command, 0, nullptr, 1, &copy, 0, nullptr);
        }
        for (const auto& [region, pitch, offset] : change.Copies)
        {
            const D3D12_TEXTURE_COPY_LOCATION source{
                .pResource = Upload->mDx.pResource,
                .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
                .PlacedFootprint = {.Offset = offset,
                                    .Footprint = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                                  .Width = region.Width,
                                                  .Height = region.Height,
                                                  .Depth = 1,
                                                  .RowPitch = pitch}},
            };
            command.mDx.pCmdList->CopyTextureRegion(&dest, region.X, region.Y, 0, &source, nullptr);
        }
        TextureBarrier sampled{};
        sampled.pTexture = image;
        sampled.mCurrentState = RESOURCE_STATE_COPY_DEST;
        sampled.mNewState = RESOURCE_STATE_SHADER_RESOURCE;
        cmdResourceBarrier(&command, 0, nullptr, 1, &sampled, 0, nullptr);
    }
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
        const auto staged = Pending.find(range.Texture);
        const auto& atlas = staged != Pending.end() ? staged->second.Replacement : Textures.at(range.Texture);
        cmdBindDescriptorSet(&command, 0, atlas.Descriptors);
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
        removeResource(atlas.Image);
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
