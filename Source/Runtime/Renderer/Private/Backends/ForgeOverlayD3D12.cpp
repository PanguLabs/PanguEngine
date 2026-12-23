#include "ForgeOverlay.h"
#include "ForgeOverlayUpload.h"

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/Direct3d12Agility/include/d3d12.h>
#include <Common_3/Resources/ResourceLoader/Interfaces/IResourceLoader.h>
#include <Result.h>
#include <cstdint>
#include <dxgiformat.h>

namespace pg::renderer::detail
{
bool ForgeOverlay::HasNativePipeline(const Pipeline& pipeline) noexcept
{
    return pipeline.mDx.pPipelineState != nullptr; // NOLINT(cppcoreguidelines-pro-type-union-access)
}

OverlayUploadAlignment ForgeOverlay::UploadAlignment() noexcept
{
    return {.RowPitch = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT, .Offset = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT};
}

bool ForgeOverlay::CreateAtlasImage(Renderer& /*device*/, TextureDesc& desc, Texture*& image) noexcept
{
    TextureLoadDesc load{};
    load.ppTexture = &image;
    load.pDesc = &desc; // NOLINT(cppcoreguidelines-pro-type-union-access)
    addResource(&load, nullptr);
    return image != nullptr && image->mDx.pResource != nullptr; // NOLINT(cppcoreguidelines-pro-type-union-access)
}

// 上传堆的持久映射由 D3D12 保持可见，图集创建时已处于 COPY_DEST。
Status ForgeOverlay::FlushBuffer(Renderer& /*device*/, Buffer& /*buffer*/, std::uint64_t /*size*/) noexcept
{
    return {};
}
void ForgeOverlay::BeginAtlasUpload(Cmd& /*command*/, Texture& /*image*/) noexcept {}
void ForgeOverlay::OrderAtlasCopies(Cmd& /*command*/, const Texture& /*image*/) noexcept {}

void ForgeOverlay::CopyAtlasImage(Cmd& command, Texture& image, const Texture& previous) noexcept
{
    // Forge 以 mDx 保存 D3D12 的原生资源。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
    command.mDx.pCmdList->CopyResource(image.mDx.pResource, previous.mDx.pResource);
}

void ForgeOverlay::CopyAtlasRect(Cmd& command, Texture& image, Buffer& upload, const CopyRect& copy) noexcept
{
    const D3D12_TEXTURE_COPY_LOCATION dest{
        .pResource = image.mDx.pResource, // NOLINT(cppcoreguidelines-pro-type-union-access)
        .Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
        .SubresourceIndex = 0,
    };
    const auto& region = copy.Region;
    const D3D12_TEXTURE_COPY_LOCATION source{
        .pResource = upload.mDx.pResource,
        .Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT,
        .PlacedFootprint =
            {
                .Offset = copy.Offset,
                .Footprint =
                    {
                        .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                        .Width = region.Width,
                        .Height = region.Height,
                        .Depth = 1,
                        .RowPitch = copy.RowPitch,
                    },
            },
    };
    command.mDx.pCmdList->CopyTextureRegion(&dest, region.X, region.Y, 0, &source, nullptr);
}
} // namespace pg::renderer::detail
