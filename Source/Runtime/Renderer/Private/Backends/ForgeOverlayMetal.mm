#include "../FrameBackend.h"
#include "ForgeOverlay.h"
#include "ForgeOverlayUpload.h"

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/Interfaces/IGraphics.h>

#import <Metal/Metal.h>

#include <cstdint>
#include <expected>
#include <span>
#include <utility>

// Forge 的 Metal 资源分配与编码器同步入口。
// NOLINTBEGIN(readability-identifier-naming)
extern "C" void addTexture(Renderer* renderer, const TextureDesc* desc, Texture** texture);
void util_barrier_required(Cmd* command, const QueueType& encoderType);
// NOLINTEND(readability-identifier-naming)

namespace pg::renderer::detail
{
namespace
{
constexpr NativeErrorSourceId kMetalCommandErrorSource{0x6d746c636d646275ULL};

[[nodiscard]] Status WaitForCompletion(id<MTLCommandBuffer> command, RendererStage stage) noexcept
{
    [command waitUntilCompleted];
    if (command.status == MTLCommandBufferStatusCompleted)
    {
        return {};
    }
    NSError* const error = command.error;
    if ([error.domain isEqualToString:MTLCommandBufferErrorDomain] == YES)
    {
        const auto cause = error.code == MTLCommandBufferErrorDeviceRemoved ? RendererError::kDeviceLost
                                                                            : RendererError::kNativeFailure;
        return std::unexpected(
            MakeRendererError(stage, cause, NativeErrorCode{.Source = kMetalCommandErrorSource, .Value = error.code}));
    }
    return std::unexpected(MakeRendererError(stage, RendererError::kNativeFailure));
}
} // namespace

bool ForgeOverlay::HasNativePipeline(const Pipeline& pipeline) noexcept { return pipeline.pRenderPipelineState != nil; }

OverlayUploadAlignment ForgeOverlay::UploadAlignment() noexcept
{
    // 这里使用 2D blit，行步长与缓冲起点按 RGBA8 的一个 texel 对齐。
    return {.RowPitch = kOverlayPixelBytes, .Offset = kOverlayPixelBytes};
}

bool ForgeOverlay::CreateAtlasImage(Renderer& device, TextureDesc& desc, Texture*& image) noexcept
{
    addTexture(&device, &desc, &image);
    return image != nullptr && image->pTexture != nil;
}

Status ForgeOverlay::FlushBuffer(Renderer& /*device*/, Buffer& buffer, std::uint64_t size) noexcept
{
    // Forge 的 CPU_TO_GPU 缓冲使用 Shared，Managed 缓冲需要显式提交写区间。
    if (buffer.pBuffer.storageMode == MTLStorageModeManaged)
    {
        [buffer.pBuffer didModifyRange:NSMakeRange(buffer.mOffset, size)];
    }
    return {};
}

void ForgeOverlay::BeginAtlasUpload(Cmd& command, Texture& /*image*/) noexcept
{
    if (command.pBlitEncoder == nil)
    {
        // Overlay 上传先于场景编码。沿用 Forge 的 fence 处理上一编码器的依赖。
        command.pBlitEncoder = [command.pCommandBuffer blitCommandEncoder];
        if (command.pBlitEncoder != nil)
        {
            util_barrier_required(&command, QUEUE_TYPE_TRANSFER);
        }
    }
}

void ForgeOverlay::CopyAtlasImage(Cmd& command, Texture& image, const Texture& previous) noexcept
{
    [command.pBlitEncoder copyFromTexture:previous.pTexture
                              sourceSlice:0
                              sourceLevel:0
                             sourceOrigin:MTLOriginMake(0, 0, 0)
                               sourceSize:MTLSizeMake(image.mWidth, image.mHeight, 1)
                                toTexture:image.pTexture
                         destinationSlice:0
                         destinationLevel:0
                        destinationOrigin:MTLOriginMake(0, 0, 0)];
}

void ForgeOverlay::OrderAtlasCopies(Cmd& /*command*/, const Texture& /*image*/) noexcept
{
    // 先克隆旧图，再按请求顺序写入同一个目标纹理，全部使用同一个 blit encoder。
}

void ForgeOverlay::CopyAtlasRect(Cmd& command, Texture& image, Buffer& upload, const CopyRect& copy) noexcept
{
    const auto& rect = copy.Region;
    [command.pBlitEncoder copyFromBuffer:upload.pBuffer
                            sourceOffset:upload.mOffset + copy.Offset
                       sourceBytesPerRow:copy.RowPitch
                     sourceBytesPerImage:0
                              sourceSize:MTLSizeMake(rect.Width, rect.Height, 1)
                               toTexture:image.pTexture
                        destinationSlice:0
                        destinationLevel:0
                       destinationOrigin:MTLOriginMake(rect.X, rect.Y, 0)];
}

bool ForgeOverlay::HasMetalDrawable(const SwapChain& chain) noexcept { return chain.mMTKDrawable != nil; }

void ForgeOverlay::ReleaseMetalDrawable(SwapChain& chain) noexcept
{
    const std::span targets{chain.ppRenderTargets, chain.mImageCount};
    targets.subspan(chain.mIndex, 1).front()->pTexture->pTexture = nil;
    chain.mMTKDrawable = nil;
}

Result<PresentResult> ForgeOverlay::PresentMetal(Queue& queue, SwapChain& chain, id<MTLCommandBuffer> rendered,
                                                 const void* context, bool (*isRetiring)(const void*) noexcept) noexcept
{
    if (!HasMetalDrawable(chain))
    {
        return PresentResult::kReattach;
    }

    id<CAMetalDrawable> const drawable = chain.mMTKDrawable;
    ReleaseMetalDrawable(chain);
    if (const auto complete = WaitForCompletion(rendered, RendererStage::kSubmit); !complete)
    {
        return std::unexpected(complete.error());
    }
    if (isRetiring(context))
    {
        return PresentResult::kReattach;
    }

    // Forge 的 queuePresent 不返回命令缓冲。图集有变更时，检查同一队列的呈现提交结果。
    id<MTLCommandBuffer> const present = [queue.pCommandQueue commandBuffer];
    [present presentDrawable:drawable];
    [present commit];
    if (const auto complete = WaitForCompletion(present, RendererStage::kSubmit); !complete)
    {
        return std::unexpected(complete.error());
    }
    // 会话在与撤销共用的锁内确认发布及图集尺寸。
    return PresentResult::kOverlayReadyToPublish;
}

Status ForgeOverlay::RetireMetalCommand(id<MTLCommandBuffer> __strong& rendered) noexcept
{
    id<MTLCommandBuffer> const retired = std::exchange(rendered, nil);
    if (retired == nil)
    {
        return {};
    }
    const auto complete = WaitForCompletion(retired, RendererStage::kDrain);
    // 已撤销的帧可以丢弃。设备移除会影响后续挂接，须交由会话处理。
    return !complete && GetRendererCause(complete.error()) == RendererError::kDeviceLost ? complete : Status{};
}
} // namespace pg::renderer::detail
