#include "Backends/ForgeOverlay.h"
#include "FrameBackend.h"

#include <OverlayDraw.h>
#include <RendererTypes.h>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <Common_3/Utilities/Interfaces/IMemory.h>

// GoogleTest 宏仍需使用标准 C++ new 和 delete。
#undef new
#undef delete

namespace
{
constexpr std::uint32_t kWidth = 3;
constexpr std::uint32_t kHeight = 2;
constexpr auto kPitch = static_cast<std::size_t>(kWidth) * pg::renderer::detail::kOverlayPixelBytes;
constexpr std::size_t kUploadOffset = 16;
using AtlasPixels = std::array<std::byte, kPitch * kHeight>;
} // namespace

@interface PanguOverlayTextureProbe : NSObject
{
@public
    AtlasPixels Pixels;
    std::vector<int>* Releases;
    int ReleaseId;
}
@end

@implementation PanguOverlayTextureProbe
- (void)dealloc
{
    if (Releases != nullptr)
    {
        Releases->push_back(ReleaseId);
    }
}
@end

@interface PanguOverlayDeviceProbe : NSObject
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor*)desc;
@end

@implementation PanguOverlayDeviceProbe
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor*)desc
{
    EXPECT_EQ(desc.pixelFormat, MTLPixelFormatRGBA8Unorm);
    EXPECT_EQ(desc.textureType, MTLTextureType2D);
    return (id<MTLTexture>)[[PanguOverlayTextureProbe alloc] init];
}
@end

@interface PanguOverlayBlitProbe : NSObject
{
@public
    std::array<std::byte, kUploadOffset + (kPitch * kHeight)> UploadBytes;
    int Copies;
}
@end

@implementation PanguOverlayBlitProbe
- (MTLStorageMode)storageMode
{
    return MTLStorageModeShared;
}

- (void)copyFromTexture:(PanguOverlayTextureProbe*)source
            sourceSlice:(NSUInteger)sourceSlice
            sourceLevel:(NSUInteger)sourceLevel
           sourceOrigin:(MTLOrigin)sourceOrigin
             sourceSize:(MTLSize)size
              toTexture:(PanguOverlayTextureProbe*)destination
       destinationSlice:(NSUInteger)destinationSlice
       destinationLevel:(NSUInteger)destinationLevel
      destinationOrigin:(MTLOrigin)destinationOrigin
{
    ++Copies;
    EXPECT_EQ(sourceSlice + sourceLevel + destinationSlice + destinationLevel, 0U);
    EXPECT_EQ(sourceOrigin.x + sourceOrigin.y + destinationOrigin.x + destinationOrigin.y, 0U);
    EXPECT_EQ(size.width, kWidth);
    EXPECT_EQ(size.height, kHeight);
    destination->Pixels = source->Pixels;
}

- (void)copyFromBuffer:(id<MTLBuffer>)source
           sourceOffset:(NSUInteger)sourceOffset
      sourceBytesPerRow:(NSUInteger)rowPitch
    sourceBytesPerImage:(NSUInteger)imagePitch
             sourceSize:(MTLSize)size
              toTexture:(PanguOverlayTextureProbe*)destination
       destinationSlice:(NSUInteger)destinationSlice
       destinationLevel:(NSUInteger)destinationLevel
      destinationOrigin:(MTLOrigin)origin
{
    ++Copies;
    EXPECT_TRUE(source == (id<MTLBuffer>)self);
    EXPECT_GE(sourceOffset, kUploadOffset);
    EXPECT_EQ(imagePitch + destinationSlice + destinationLevel, 0U);
    const auto rowBytes = size.width * pg::renderer::detail::kOverlayPixelBytes;
    for (NSUInteger row = 0; row < size.height; ++row)
    {
        const auto input = std::span{UploadBytes}.subspan(sourceOffset + (row * rowPitch), rowBytes);
        const auto offset = ((origin.y + row) * kPitch) + (origin.x * pg::renderer::detail::kOverlayPixelBytes);
        std::ranges::copy(input, std::span{destination->Pixels}.subspan(offset).begin());
    }
}
@end

@interface PanguOverlayCommandProbe : NSObject
{
@private
    MTLCommandBufferStatus StatusValue;
    NSError* ErrorValue;
@public
    PanguOverlayBlitProbe* Blit;
    int Presents;
    int Waits;
    int Commits;
    bool* RevokeOnWait;
}
@property MTLCommandBufferStatus status;
@property(strong) NSError* error;
@end

@implementation PanguOverlayCommandProbe
@synthesize status = StatusValue;
@synthesize error = ErrorValue;

- (id<MTLBlitCommandEncoder>)blitCommandEncoder
{
    return (id<MTLBlitCommandEncoder>)Blit;
}
- (void)presentDrawable:(id<MTLDrawable>)drawable
{
    EXPECT_NE(drawable, nil);
    ++Presents;
}
- (void)commit
{
    ++Commits;
}
- (void)waitUntilCompleted
{
    ++Waits;
    if (RevokeOnWait != nullptr)
    {
        *RevokeOnWait = true;
    }
}
@end

@interface PanguOverlayQueueProbe : NSObject
{
@public
    PanguOverlayCommandProbe* Present;
}
@end

@implementation PanguOverlayQueueProbe
- (id<MTLCommandBuffer>)commandBuffer
{
    return (id<MTLCommandBuffer>)Present;
}
@end

namespace pg::renderer::detail
{
class ForgeOverlayTestAccess
{
public:
    static void SetUpload(ForgeOverlay& overlay, Buffer* buffer) { overlay.Upload = buffer; }

    [[nodiscard]] static Texture* Published(const ForgeOverlay& overlay, OverlayTextureId id)
    {
        const auto* atlas = overlay.FindPublishedAtlas(id);
        return atlas != nullptr ? atlas->Image : nullptr;
    }

    [[nodiscard]] static Texture* Staged(const ForgeOverlay& overlay, OverlayTextureId id)
    {
        return overlay.Pending.at(id).Replacement.Image;
    }

    static void WatchRelease(ForgeOverlay& overlay, OverlayTextureId textureId, std::vector<int>& order)
    {
        const auto& atlas = overlay.Pending.at(textureId).Replacement;
        auto* const texture = (PanguOverlayTextureProbe*)atlas.Image->pTexture;
        texture->Releases = &order;
        texture->ReleaseId = 2;
        auto* const descriptor = [[PanguOverlayTextureProbe alloc] init];
        descriptor->Releases = &order;
        descriptor->ReleaseId = 1;
        atlas.Descriptors->mArgumentEncoder = (id<MTLArgumentEncoder>)descriptor;
    }
};

namespace
{
using TestAccess = ForgeOverlayTestAccess;
constexpr OverlayTextureId kAtlas{.DeviceGeneration = 1, .Value = 1};
constexpr OverlayTextureId kNextAtlas{.DeviceGeneration = 2, .Value = 1};
constexpr auto kOriginal = std::byte{0x31};
constexpr auto kUpdate = std::byte{0x62};

class MetalOverlay : public testing::Test
{
protected:
    void SetUp() override
    {
        MemoryReady = initMemAlloc("MetalOverlayTests");
        ASSERT_TRUE(MemoryReady);
        Device.pDevice = (id<MTLDevice>)[[PanguOverlayDeviceProbe alloc] init];
        Device.pGpu = &Gpu;
        Blit = [[PanguOverlayBlitProbe alloc] init];
        Upload.pBuffer = (id<MTLBuffer>)Blit;
        Upload.pCpuMappedAddress = std::span{Blit->UploadBytes}.subspan(kUploadOffset).data();
        Upload.mSize = kPitch * kHeight;
        Upload.mOffset = kUploadOffset;
        TestAccess::SetUpload(Overlay, &Upload);

        DrawCommands = [[PanguOverlayCommandProbe alloc] init];
        DrawCommands.status = MTLCommandBufferStatusCompleted;
        DrawCommands->Blit = Blit;
        PresentCommands = [[PanguOverlayCommandProbe alloc] init];
        PresentCommands.status = MTLCommandBufferStatusCompleted;
        auto* const queue = [[PanguOverlayQueueProbe alloc] init];
        queue->Present = PresentCommands;
        CommandQueue.pCommandQueue = (id<MTLCommandQueue>)queue;
        Command.pCommandBuffer = (id<MTLCommandBuffer>)DrawCommands;
        Command.pQueue = &CommandQueue;

        Target.pTexture = static_cast<Texture*>(tf_calloc_memalign(1, alignof(Texture), sizeof(Texture)));
        ASSERT_NE(Target.pTexture, nullptr);
        Target.mSampleCount = SAMPLE_COUNT_1;
        Chain.ppRenderTargets = &TargetSlot;
        Chain.mImageCount = 1;
        Pixels.fill(kOriginal);
    }

    void TearDown() override
    {
        TestAccess::SetUpload(Overlay, nullptr);
        Overlay.Close(Device);
        if (MemoryReady)
        {
            tf_free(Target.pTexture);
            exitMemAlloc();
        }
    }

    [[nodiscard]] Status Create(OverlayTextureId id = kAtlas)
    {
        const OverlayAtlasUpdate update{
            .Kind = OverlayAtlasUpdateKind::kCreate,
            .Texture = id,
            .Region = {.Width = kWidth, .Height = kHeight},
            .RowPitch = kPitch,
            .Pixels = Pixels,
        };
        OverlayDraw draw{};
        draw.AtlasUpdates = std::span{&update, 1};
        return Overlay.Prepare(Device, Target, draw);
    }

    [[nodiscard]] Status Update()
    {
        const std::array patch{kUpdate, kUpdate, kUpdate, kUpdate};
        const OverlayAtlasUpdate update{
            .Kind = OverlayAtlasUpdateKind::kUpdate,
            .Texture = kAtlas,
            .Region = {.X = 1, .Y = 1, .Width = 1, .Height = 1},
            .RowPitch = patch.size(),
            .Pixels = patch,
        };
        OverlayDraw draw{};
        draw.AtlasUpdates = std::span{&update, 1};
        return Overlay.Prepare(Device, Target, draw);
    }

    [[nodiscard]] Result<PresentResult> Present(bool withDrawable = true)
    {
        if (withDrawable)
        {
            Chain.mMTKDrawable = (id<CAMetalDrawable>)[[NSObject alloc] init];
        }
        return ForgeOverlay::PresentMetal(CommandQueue, Chain, (id<MTLCommandBuffer>)DrawCommands, &Retiring,
                                          [](const void* state) noexcept { return *static_cast<const bool*>(state); });
    }

    // GoogleTest 的派生用例直接检查这些资源与原生调用记录。
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    Renderer Device{};
    ForgeOverlay Overlay;
    Queue CommandQueue{};
    Cmd Command{};
    Buffer Upload{};
    SwapChain Chain{};
    PanguOverlayBlitProbe* Blit{};
    PanguOverlayCommandProbe* DrawCommands{};
    PanguOverlayCommandProbe* PresentCommands{};
    AtlasPixels Pixels{};
    std::vector<int> Releases;
    bool Retiring{};
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)

private:
    GpuDesc Gpu{};
    // Forge 的 SampleCount 没有零值，由 SetUp 填入单采样。
    RenderTarget Target{}; // NOLINT(bugprone-invalid-enum-default-initialization)
    RenderTarget* TargetSlot{&Target};
    bool MemoryReady{};
};

TEST_F(MetalOverlay, PartialAtlas)
{
    ASSERT_TRUE(Create());
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    ASSERT_EQ(Present(), PresentResult::kOverlayReadyToPublish);
    EXPECT_EQ(DrawCommands->Waits, 1);
    EXPECT_EQ(PresentCommands->Waits, 1);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), nullptr);
    Overlay.Publish();
    auto* original = TestAccess::Published(Overlay, kAtlas);
    ASSERT_NE(original, nullptr);

    ASSERT_TRUE(Update());
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    auto* replacement = TestAccess::Staged(Overlay, kAtlas);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), original);
    EXPECT_EQ(((PanguOverlayTextureProbe*)original->pTexture)->Pixels, Pixels);
    auto expected = Pixels;
    std::ranges::fill(std::span{expected}.subspan(kPitch + kOverlayPixelBytes, kOverlayPixelBytes), kUpdate);
    EXPECT_EQ(((PanguOverlayTextureProbe*)replacement->pTexture)->Pixels, expected);
    EXPECT_EQ(Blit->Copies, 3);
    ASSERT_EQ(Present(), PresentResult::kOverlayReadyToPublish);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), original);
    Overlay.Publish();
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), replacement);
    EXPECT_EQ(PresentCommands->Presents, 2);
    EXPECT_EQ(DrawCommands->Waits, 2);
    EXPECT_EQ(PresentCommands->Waits, 2);
}

TEST_F(MetalOverlay, NoDrawable)
{
    ASSERT_TRUE(Create());
    EXPECT_FALSE(Overlay.HasMetalDrawable(Chain));
    EXPECT_EQ(Present(false), PresentResult::kReattach);
    EXPECT_EQ(DrawCommands->Waits, 0);
    EXPECT_EQ(PresentCommands->Presents, 0);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), nullptr);
}

TEST_F(MetalOverlay, FailedSubmit)
{
    ASSERT_TRUE(Create());
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    ASSERT_EQ(Present(), PresentResult::kOverlayReadyToPublish);
    Overlay.Publish();
    auto* published = TestAccess::Published(Overlay, kAtlas);

    ASSERT_TRUE(Update());
    TestAccess::WatchRelease(Overlay, kAtlas, Releases);
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    DrawCommands.status = MTLCommandBufferStatusError;
    EXPECT_FALSE(Present());
    EXPECT_EQ(PresentCommands->Presents, 1);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), published);
    EXPECT_TRUE(Releases.empty());

    ASSERT_TRUE(Update());
    EXPECT_EQ(Releases, (std::vector{1, 2}));
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    DrawCommands.status = MTLCommandBufferStatusCompleted;
    PresentCommands.status = MTLCommandBufferStatusError;
    PresentCommands.error = [NSError errorWithDomain:MTLCommandBufferErrorDomain
                                                code:MTLCommandBufferErrorDeviceRemoved
                                            userInfo:nil];
    const auto failed = Present();
    ASSERT_FALSE(failed);
    EXPECT_EQ(GetRendererCause(failed.error()), RendererError::kDeviceLost);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), published);
}

TEST_F(MetalOverlay, Reopen)
{
    ASSERT_TRUE(Create());
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    ASSERT_EQ(Present(), PresentResult::kOverlayReadyToPublish);
    Overlay.Publish();
    auto* published = TestAccess::Published(Overlay, kAtlas);

    ASSERT_TRUE(Update());
    TestAccess::WatchRelease(Overlay, kAtlas, Releases);
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    PresentCommands->RevokeOnWait = &Retiring;
    ASSERT_EQ(Present(), PresentResult::kOverlayReadyToPublish);
    EXPECT_TRUE(Retiring);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), published);
    EXPECT_TRUE(Releases.empty());
    Overlay.RetireSurface(Device);
    EXPECT_EQ(Releases, (std::vector{1, 2}));
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), published);

    TestAccess::SetUpload(Overlay, nullptr);
    Overlay.Close(Device);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), nullptr);
    TestAccess::SetUpload(Overlay, &Upload);
    Retiring = false;
    PresentCommands->RevokeOnWait = nullptr;
    ASSERT_TRUE(Create(kNextAtlas));
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    EXPECT_EQ(TestAccess::Published(Overlay, kNextAtlas), nullptr);
    ASSERT_EQ(Present(), PresentResult::kOverlayReadyToPublish);
    Overlay.Publish();
    EXPECT_NE(TestAccess::Published(Overlay, kNextAtlas), nullptr);
}

TEST_F(MetalOverlay, RetireReportsDeviceRemoval)
{
    ASSERT_TRUE(Create());
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    TestAccess::WatchRelease(Overlay, kAtlas, Releases);
    DrawCommands.status = MTLCommandBufferStatusError;
    DrawCommands.error = [NSError errorWithDomain:MTLCommandBufferErrorDomain
                                             code:MTLCommandBufferErrorDeviceRemoved
                                         userInfo:nil];

    const auto retired = ForgeOverlay::RetireMetalCommand(Command.pCommandBuffer);
    ASSERT_FALSE(retired);
    EXPECT_EQ(GetRendererStage(retired.error()), RendererStage::kDrain);
    EXPECT_EQ(GetRendererCause(retired.error()), RendererError::kDeviceLost);
    const auto native = retired.error().Native();
    if (!native)
    {
        FAIL() << "Retirement must preserve the native Metal error.";
    }
    EXPECT_EQ(native->Value, MTLCommandBufferErrorDeviceRemoved);
    EXPECT_EQ(Command.pCommandBuffer, nil);
    EXPECT_EQ(DrawCommands->Waits, 1);
    EXPECT_EQ(PresentCommands->Presents, 0);
    EXPECT_EQ(TestAccess::Published(Overlay, kAtlas), nullptr);
    EXPECT_TRUE(Releases.empty());
    Overlay.RetireSurface(Device);
    EXPECT_EQ(Releases, (std::vector{1, 2}));
    EXPECT_TRUE(ForgeOverlay::RetireMetalCommand(Command.pCommandBuffer));
    EXPECT_EQ(DrawCommands->Waits, 1);
}

class MetalOverlayGpu : public MetalOverlay
{
protected:
    [[nodiscard]] id<MTLCommandBuffer> BeginCommands()
    {
        const id<MTLCommandBuffer> commands = [CommandQueue.pCommandQueue commandBuffer];
        Command.pCommandBuffer = commands;
        return commands;
    }

    void EndUpload()
    {
        [Command.pBlitEncoder endEncoding];
        Command.pBlitEncoder = nil;
        // 离屏测试在 CPU 等待每次提交完成，无后续 Forge 渲染编码器消费屏障。
        CommandQueue.mBarrierFlags = 0;
    }
};

TEST_F(MetalOverlayGpu, PartialAtlasReadback)
{
    Device.pDevice = MTLCreateSystemDefaultDevice();
    if (Device.pDevice == nil)
    {
        GTEST_SKIP() << "Metal device unavailable";
    }
    CommandQueue.pCommandQueue = [Device.pDevice newCommandQueue];
    Upload.pBuffer = [Device.pDevice newBufferWithLength:kUploadOffset + Upload.mSize
                                                 options:MTLResourceStorageModeShared];
    const id<MTLBuffer> readback = [Device.pDevice newBufferWithLength:Pixels.size()
                                                               options:MTLResourceStorageModeShared];
    ASSERT_NE(CommandQueue.pCommandQueue, nil);
    ASSERT_NE(Upload.pBuffer, nil);
    ASSERT_NE(readback, nil);
    const std::span mapped{static_cast<std::byte*>(Upload.pBuffer.contents), kUploadOffset + Upload.mSize};
    Upload.pCpuMappedAddress = mapped.subspan(kUploadOffset).data();

    ASSERT_TRUE(Create());
    const auto initial = BeginCommands();
    ASSERT_NE(initial, nil);
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    EndUpload();
    [initial commit];
    [initial waitUntilCompleted];
    ASSERT_EQ(initial.status, MTLCommandBufferStatusCompleted);
    Overlay.Publish();

    ASSERT_TRUE(Update());
    const auto updated = BeginCommands();
    ASSERT_NE(updated, nil);
    ASSERT_TRUE(Overlay.RecordUploads(Command));
    EndUpload();
    const id<MTLBlitCommandEncoder> copy = [updated blitCommandEncoder];
    ASSERT_NE(copy, nil);
    [copy copyFromTexture:TestAccess::Staged(Overlay, kAtlas)->pTexture
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake(kWidth, kHeight, 1)
                        toBuffer:readback
               destinationOffset:0
          destinationBytesPerRow:kPitch
        destinationBytesPerImage:0];
    [copy endEncoding];
    [updated commit];
    [updated waitUntilCompleted];
    ASSERT_EQ(updated.status, MTLCommandBufferStatusCompleted);

    auto expected = Pixels;
    std::ranges::fill(std::span{expected}.subspan(kPitch + kOverlayPixelBytes, kOverlayPixelBytes), kUpdate);
    EXPECT_TRUE(
        std::ranges::equal(std::span{static_cast<const std::byte*>(readback.contents), expected.size()}, expected));
}
} // namespace
} // namespace pg::renderer::detail
