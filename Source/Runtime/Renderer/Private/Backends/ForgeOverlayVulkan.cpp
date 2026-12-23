#include "ForgeOverlay.h"
#include "ForgeOverlayUpload.h"
#include "ForgeSceneResources.h"

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanMemoryAllocator/VulkanMemoryAllocator.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/volk/volk.h>

#include <cstdint>
#include <expected>

#ifdef Status
#undef Status
#endif

// 通过 Forge 后端直接分配图像，首次布局转换随 Overlay 命令提交。
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" void addTexture(Renderer* renderer, const TextureDesc* desc, Texture** texture);

namespace pg::renderer::detail
{
namespace
{
constexpr VkImageSubresourceLayers kAtlasLayers{
    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
    .mipLevel = 0,
    .baseArrayLayer = 0,
    .layerCount = 1,
};
} // namespace

bool ForgeOverlay::HasNativePipeline(const Pipeline& pipeline) noexcept
{
    return pipeline.mVk.pPipeline != VK_NULL_HANDLE;
}

OverlayUploadAlignment ForgeOverlay::UploadAlignment() noexcept
{
    // RGBA8 texel 大小同时约束行步长和 buffer offset。
    return {.RowPitch = kOverlayPixelBytes, .Offset = kOverlayPixelBytes};
}

bool ForgeOverlay::CreateAtlasImage(Renderer& device, TextureDesc& desc, Texture*& image) noexcept
{
    addTexture(&device, &desc, &image);
    return image != nullptr && image->mVk.pImage != VK_NULL_HANDLE && image->mVk.pSRVDescriptor != VK_NULL_HANDLE;
}

Status ForgeOverlay::FlushBuffer(Renderer& device, Buffer& buffer, std::uint64_t size) noexcept
{
    const auto result = vmaFlushAllocation(device.mVk.pVmaAllocator, buffer.mVk.pAllocation, 0, size);
    if (result == VK_SUCCESS)
    {
        return {};
    }
    const auto cause = result == VK_ERROR_DEVICE_LOST ? RendererError::kDeviceLost : RendererError::kAssetUploadFailed;
    return std::unexpected(
        MakeRendererError(RendererStage::kSubmit, cause, NativeErrorCode{.Source = kVkResultSource, .Value = result}));
}

void ForgeOverlay::BeginAtlasUpload(Cmd& command, Texture& image) noexcept
{
    TextureBarrier initial{};
    initial.pTexture = &image;
    initial.mCurrentState = RESOURCE_STATE_UNDEFINED;
    initial.mNewState = RESOURCE_STATE_COPY_DEST;
    cmdResourceBarrier(&command, 0, nullptr, 1, &initial, 0, nullptr);
}

void ForgeOverlay::CopyAtlasImage(Cmd& command, Texture& image, const Texture& previous) noexcept
{
    const VkImageCopy copy{
        .srcSubresource = kAtlasLayers,
        .srcOffset = {},
        .dstSubresource = kAtlasLayers,
        .dstOffset = {},
        .extent = {.width = image.mWidth, .height = image.mHeight, .depth = 1},
    };
    vkCmdCopyImage(command.mVk.pCmdBuf, previous.mVk.pImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.mVk.pImage,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

void ForgeOverlay::OrderAtlasCopies(Cmd& command, const Texture& image) noexcept
{
    // 图集克隆和后续更新都写入目标，同一批中的矩形也可能重叠。
    const VkImageMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image.mVk.pImage,
        .subresourceRange =
            {
                .aspectMask = kAtlasLayers.aspectMask,
                .baseMipLevel = kAtlasLayers.mipLevel,
                .levelCount = 1,
                .baseArrayLayer = kAtlasLayers.baseArrayLayer,
                .layerCount = kAtlasLayers.layerCount,
            },
    };
    vkCmdPipelineBarrier(command.mVk.pCmdBuf, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &barrier);
}

void ForgeOverlay::CopyAtlasRect(Cmd& command, Texture& image, Buffer& upload, const CopyRect& copy) noexcept
{
    const auto& region = copy.Region;
    const VkBufferImageCopy area{
        .bufferOffset = copy.Offset,
        .bufferRowLength = copy.RowLength(),
        .bufferImageHeight = 0,
        .imageSubresource = kAtlasLayers,
        .imageOffset = {.x = static_cast<std::int32_t>(region.X), .y = static_cast<std::int32_t>(region.Y), .z = 0},
        .imageExtent = {.width = region.Width, .height = region.Height, .depth = 1},
    };
    vkCmdCopyBufferToImage(command.mVk.pCmdBuf, upload.mVk.pBuffer, image.mVk.pImage,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &area);
}
} // namespace pg::renderer::detail
