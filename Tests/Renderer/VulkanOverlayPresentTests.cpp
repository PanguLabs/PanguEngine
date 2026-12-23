#include "Backends/ForgeOverlay.h"
#include "Backends/ForgeSceneResources.h"
#include "FakeFrameBackend.h"
#include "FrameBackend.h"
#include "NativeSurface.h"
#include "RendererShutdown.h"

#include <Error.h>
#include <OverlayDraw.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <Common_3/Graphics/Interfaces/IGraphics.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vk_platform.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>
#include <Common_3/Graphics/ThirdParty/OpenSource/volk/volk.h>
#include <Common_3/Utilities/Interfaces/IThread.h>

#include "Backends/ForgeSurfaceRetirement.h"
#include "Backends/VulkanCommandFence.h"
#include "Backends/VulkanOverlayPresent.h"

namespace pg::renderer::detail
{
class ForgeOverlayTestAccess final
{
public:
    static void Stage(ForgeOverlay& overlay, OverlayTextureId id, Texture& image, DescriptorSet& set)
    {
        overlay.Pending[id].Replacement = {.Image = &image, .Descriptors = &set};
    }

    [[nodiscard]] static const Texture* Published(const ForgeOverlay& overlay, OverlayTextureId id)
    {
        const auto* atlas = overlay.FindPublishedAtlas(id);
        return atlas == nullptr ? nullptr : atlas->Image;
    }

    [[nodiscard]] static const DescriptorSet* DrawBinding(const ForgeOverlay& overlay, OverlayTextureId id)
    {
        return overlay.AtlasForDraw(id).Descriptors;
    }
};

namespace
{
struct AtlasReleaseProbe
{
    std::vector<const void*> Released;
    std::vector<const void*> RetirementEvents;
    VkResult FenceQuery{VK_NOT_READY};
    VkResult FenceWait{VK_SUCCESS};
    VkQueue PresentQueue{};
    VkResult GraphicsIdle{VK_SUCCESS};
    VkResult PresentIdle{VK_SUCCESS};
    bool RecoverPresentIdle{};
    std::size_t WaitCalls{};

    void RecordRelease(const void* resource)
    {
        Released.push_back(resource);
        RetirementEvents.push_back(resource);
    }
};

// Volk 和 GNU 链接器包装的回调没有用户数据参数，探针只安装在当前测试线程。
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local AtlasReleaseProbe* gAtlasProbe{};

class ScopedAtlasReleaseProbe final
{
public:
    explicit ScopedAtlasReleaseProbe(AtlasReleaseProbe& probe) noexcept { gAtlasProbe = &probe; }
    ~ScopedAtlasReleaseProbe() { gAtlasProbe = nullptr; }

    ScopedAtlasReleaseProbe(const ScopedAtlasReleaseProbe&) = delete;
    ScopedAtlasReleaseProbe& operator=(const ScopedAtlasReleaseProbe&) = delete;
    ScopedAtlasReleaseProbe(ScopedAtlasReleaseProbe&&) = delete;
    ScopedAtlasReleaseProbe& operator=(ScopedAtlasReleaseProbe&&) = delete;
};

VKAPI_ATTR VkResult VKAPI_CALL QueryAtlasFence(VkDevice /*device*/, VkFence /*fence*/)
{
    return gAtlasProbe->FenceQuery;
}

VKAPI_ATTR VkResult VKAPI_CALL WaitForAtlasFence(VkDevice /*device*/, std::uint32_t count, const VkFence* /*fences*/,
                                                 VkBool32 all, std::uint64_t timeout)
{
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(all, VK_TRUE);
    EXPECT_EQ(timeout, std::numeric_limits<std::uint64_t>::max());
    ++gAtlasProbe->WaitCalls;
    return gAtlasProbe->FenceWait;
}

class AtlasFrameBackend final : public FakeFrameBackend
{
public:
    [[nodiscard]] ForgeOverlay& GetOverlay() noexcept { return Overlay; }

private:
    [[nodiscard]] Status WaitForCommandFence(RendererStage stage) noexcept override
    {
        return WaitForVulkanCommandFence(stage, VK_NULL_HANDLE, VK_NULL_HANDLE, QueryAtlasFence, WaitForAtlasFence);
    }

    [[nodiscard]] Status PrepareGeometry(FrameDraw draw) noexcept override
    {
        return Overlay.Prepare(Device, Target, *draw.Overlay);
    }

    ForgeOverlay Overlay;
    Renderer Device{};
    // 空绘制只经过资源回收，实际颜色附件及采样数不用创建。
    RenderTarget Target{}; // NOLINT(bugprone-invalid-enum-default-initialization)
};

struct PresentProbe
{
    VkResult Result{VK_SUCCESS};
    VkQueue QueueHandle{};
    VkSemaphore Wait{};
    VkSwapchainKHR SwapChainHandle{};
    std::size_t Calls{};
};

// Volk 入口没有用户数据参数。测试在同一线程设置探针并同步调用。
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local PresentProbe* gProbe{};

template <class Handle>
[[nodiscard]] Handle ProbeHandle(void* address) noexcept
{
    // 用不同地址模拟原生不透明句柄。探针只比较，驱动不接收这些句柄。
    return static_cast<Handle>(address);
}

VKAPI_ATTR VkResult VKAPI_CALL WaitForRetiringQueue(VkQueue queue)
{
    auto& probe = *gAtlasProbe;
    probe.RetirementEvents.push_back(queue);
    if (queue != probe.PresentQueue)
    {
        return probe.GraphicsIdle;
    }
    return probe.RecoverPresentIdle ? std::exchange(probe.PresentIdle, VK_SUCCESS) : probe.PresentIdle;
}

class SurfaceRetirementBackend final : public FakeFrameBackend
{
public:
    SurfaceRetirementBackend()
        : MutexReady(initMutex(&SubmitMutex))
    {
        Graphics.mVk.pQueue = ProbeHandle<VkQueue>(&Graphics);
        Graphics.mVk.pSubmitMutex = &SubmitMutex;
        ChainStorage.mVk.pPresentQueue = ProbeHandle<VkQueue>(&PresentQueueToken);
    }

    SurfaceRetirementBackend(const SurfaceRetirementBackend&) = delete;
    SurfaceRetirementBackend& operator=(const SurfaceRetirementBackend&) = delete;
    SurfaceRetirementBackend(SurfaceRetirementBackend&&) = delete;
    SurfaceRetirementBackend& operator=(SurfaceRetirementBackend&&) = delete;

    ~SurfaceRetirementBackend() override
    {
        if (MutexReady)
        {
            exitMutex(&SubmitMutex);
        }
    }

    [[nodiscard]] ForgeOverlay& GetOverlay() noexcept { return Overlay; }
    [[nodiscard]] const void* GraphicsHandle() const noexcept { return Graphics.mVk.pQueue; }
    [[nodiscard]] const void* SwapChainResource() const noexcept { return &ChainStorage; }
    [[nodiscard]] const void* PresentReadyResource() const noexcept { return &PresentReady; }
    [[nodiscard]] const void* AvailableResource() const noexcept { return &Available; }
    [[nodiscard]] VkQueue PresentHandle() const noexcept { return ChainStorage.mVk.pPresentQueue; }
    [[nodiscard]] std::size_t Presents() const noexcept { return PresentCount; }
    void InjectPresent(VkResult result) noexcept { NextResult = result; }

    [[nodiscard]] Status Attach(NativeSurface surface, PixelSize size) noexcept override
    {
        const auto status = FakeFrameBackend::Attach(surface, size);
        if (status)
        {
            EXPECT_TRUE(MutexReady);
            EXPECT_EQ(Chain, nullptr);
            Chain = &ChainStorage;
            Ready = &PresentReady;
            ImageAvailable = &Available;
        }
        return status;
    }

    [[nodiscard]] Result<AcquireResult> Acquire() noexcept override
    {
        return Rebuild ? Result<AcquireResult>{AcquireResult::kReattach} : FakeFrameBackend::Acquire();
    }

    [[nodiscard]] Result<PresentResult> PresentImage() noexcept override
    {
        ++PresentCount;
        return CompleteVulkanOverlayPresent(std::exchange(NextResult, VK_SUCCESS), Status{}, Rebuild,
                                            [this] noexcept { Overlay.Publish(); });
    }

    [[nodiscard]] Status RetireSurface() noexcept override
    {
        if (Chain == nullptr)
        {
            return {};
        }
        return RetireVulkanSurface(Graphics, *Chain, DeviceLost, WaitForRetiringQueue,
                                   [this] noexcept
                                   {
                                       Overlay.RetireSurface(Device);
                                       ReleaseForgeSwapChain(Device, Chain, std::span{&Ready, 1}, ImageAvailable);
                                       Ready = nullptr;
                                       Rebuild = false;
                                   });
    }

    [[nodiscard]] Status Close() noexcept override
    {
        EXPECT_EQ(Chain, nullptr);
        Overlay.Close(Device);
        return FakeFrameBackend::Close();
    }

private:
    ForgeOverlay Overlay;
    Renderer Device{};
    Mutex SubmitMutex{};
    Queue Graphics{};
    std::byte PresentQueueToken{};
    SwapChain ChainStorage{};
    SwapChain* Chain{};
    Semaphore PresentReady{};
    Semaphore Available{};
    Semaphore* Ready{};
    Semaphore* ImageAvailable{};
    VkResult NextResult{VK_SUCCESS};
    std::size_t PresentCount{};
    bool MutexReady{};
    bool DeviceLost{};
    bool Rebuild{};
};

VKAPI_ATTR VkResult VKAPI_CALL RecordPresent(VkQueue queue, const VkPresentInfoKHR* present)
{
    auto& probe = *gProbe;
    ++probe.Calls;
    EXPECT_EQ(queue, probe.QueueHandle);
    EXPECT_EQ(present->waitSemaphoreCount, 1U);
    if (present->waitSemaphoreCount == 1)
    {
        EXPECT_EQ(*present->pWaitSemaphores, probe.Wait);
    }
    EXPECT_EQ(present->swapchainCount, 1U);
    EXPECT_EQ(*present->pSwapchains, probe.SwapChainHandle);
    EXPECT_EQ(*present->pImageIndices, 1U);
    return probe.Result;
}

class ScopedPresentProbe final
{
public:
    explicit ScopedPresentProbe(PresentProbe& probe) noexcept { gProbe = &probe; }
    ~ScopedPresentProbe()
    {
        gProbe = nullptr;
        vkQueuePresentKHR = Original;
    }

    ScopedPresentProbe(const ScopedPresentProbe&) = delete;
    ScopedPresentProbe& operator=(const ScopedPresentProbe&) = delete;
    ScopedPresentProbe(ScopedPresentProbe&&) = delete;
    ScopedPresentProbe& operator=(ScopedPresentProbe&&) = delete;

private:
    PFN_vkQueuePresentKHR Original = std::exchange(vkQueuePresentKHR, RecordPresent);
};

TEST(VulkanOverlayPresent, Transaction)
{
    Mutex mutex{};
    ASSERT_TRUE(initMutex(&mutex));
    const GpuDesc gpu{};
    Renderer device{};
    device.pGpu = &gpu;
    device.mVk.pDevice = ProbeHandle<VkDevice>(&device);
    Queue queue{};
    queue.mVk.pQueue = ProbeHandle<VkQueue>(&queue);
    queue.mVk.pSubmitMutex = &mutex;
    queue.mVk.pRenderer = &device;
    SwapChain chain{};
    chain.mVk.pSwapChain = ProbeHandle<VkSwapchainKHR>(&chain);
    chain.mVk.pPresentQueue = ProbeHandle<VkQueue>(&chain);
    Semaphore ready{};
    ready.mVk.pSemaphore = ProbeHandle<VkSemaphore>(&ready);
    auto* wait = &ready;
    const QueuePresentDesc desc{
        .pSwapChain = &chain,
        .ppWaitSemaphores = &wait,
        .mWaitSemaphoreCount = 1,
        .mIndex = 1,
        .mSubmitDone = true,
    };
    PresentProbe probe{
        .QueueHandle = chain.mVk.pPresentQueue,
        .Wait = ready.mVk.pSemaphore,
        .SwapChainHandle = chain.mVk.pSwapChain,
    };
    const ScopedPresentProbe scoped{probe};
    std::size_t publications{};
    constexpr auto kAtlasVersion = 7U;
    unsigned int publishedVersion{};
    const auto runFrame = [&](VkResult native, bool& rebuild)
    {
        const auto previousCalls = probe.Calls;
        ready.mVk.mSignaled = true;
        probe.Result = native;
        const auto present = panguQueuePresentWithResult(&queue, &desc);
        EXPECT_EQ(present, native);
        EXPECT_EQ(probe.Calls, previousCalls + 1);
        EXPECT_FALSE(ready.mVk.mSignaled);
        return CompleteVulkanOverlayPresent(present, Status{}, rebuild,
                                            [&] noexcept
                                            {
                                                ++publications;
                                                publishedVersion = kAtlasVersion;
                                            });
    };
    bool rebuild{};
    EXPECT_EQ(runFrame(VK_SUCCESS, rebuild), PresentResult::kRequested);
    EXPECT_EQ(publications, 1U);
    EXPECT_EQ(publishedVersion, kAtlasVersion);
    EXPECT_FALSE(rebuild);

    EXPECT_EQ(runFrame(VK_SUBOPTIMAL_KHR, rebuild), PresentResult::kRequested);
    EXPECT_EQ(publications, 2U);
    EXPECT_EQ(publishedVersion, kAtlasVersion);
    EXPECT_TRUE(rebuild);
    rebuild = false;

    EXPECT_EQ(runFrame(VK_ERROR_OUT_OF_DATE_KHR, rebuild), PresentResult::kReattach);
    EXPECT_FALSE(rebuild);
    for (const auto native : {VK_ERROR_DEVICE_LOST, VK_ERROR_SURFACE_LOST_KHR})
    {
        const auto result = runFrame(native, rebuild);
        EXPECT_FALSE(result);
        if (!result)
        {
            EXPECT_EQ(GetRendererStage(result.error()), RendererStage::kSubmit);
            EXPECT_EQ(GetRendererCause(result.error()),
                      native == VK_ERROR_DEVICE_LOST ? RendererError::kDeviceLost : RendererError::kNativeFailure);
            const NativeErrorCode expected{.Source = kVkResultSource, .Value = native};
            EXPECT_EQ(result.error().Native(), expected);
        }
        EXPECT_FALSE(rebuild);
    }
    EXPECT_EQ(publications, 2U);
    EXPECT_EQ(publishedVersion, kAtlasVersion);
    exitMutex(&mutex);
}

TEST(VulkanOverlayPresent, RetryAfterReattachAndDeviceLoss)
{
    FakeFrameBackend* backend{};
    auto session = RendererSessionTestAccess::Make(backend);
    constexpr SurfaceId kFirstSurface{1};
    constexpr SurfaceId kSecondSurface{2};
    const NativeSurface window{WaylandSurface{}};
    constexpr PixelSize kSize{.Width = 640, .Height = 480};
    constexpr LinearColor kClear{.R = 0.F, .G = 0.F, .B = 0.F, .A = 1.F};
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kFirstSurface, window, kSize));
    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    constexpr std::array<std::byte, 4> kPixels{};
    OverlayAtlasUpdate atlasUpload{
        .Kind = OverlayAtlasUpdateKind::kCreate,
        .Texture = atlas,
        .Region = {.X = 0, .Y = 0, .Width = 1, .Height = 1},
        .RowPitch = 4,
        .Pixels = kPixels,
    };
    const std::span upload{&atlasUpload, 1};
    const OverlayDraw draw{.Vertices = {}, .Indices = {}, .Ranges = {}, .AtlasUpdates = upload};
    constexpr RenderView kView{};
    const auto present = [&] { return session.PresentOverlay(std::nullopt, kView, kClear, draw); };
    bool rebuild{};
    const auto unexpectedPublish = [] noexcept { ADD_FAILURE() << "A rejected atlas must stay unpublished."; };
    const auto outOfDate = CompleteVulkanOverlayPresent(VK_ERROR_OUT_OF_DATE_KHR, Status{}, rebuild, unexpectedPublish);
    ASSERT_TRUE(outOfDate);
    backend->Controls().NextPresent = *outOfDate;
    ASSERT_EQ(present(), FrameResult::kReattach);
    EXPECT_EQ(backend->Observations().Events.back().Call, BackendCall::kRetireSurface);
    ASSERT_TRUE(session.Attach(kSecondSurface, window, kSize));
    // 在同一设备上按原 ID 重试。若失败帧已登记图集，重复创建会被拒绝。
    ASSERT_EQ(present(), FrameResult::kPresentRequested);

    const auto lost = CompleteVulkanOverlayPresent(VK_ERROR_DEVICE_LOST, Status{}, rebuild, unexpectedPublish);
    ASSERT_FALSE(lost);
    backend->Controls().NextPresentError = lost.error();
    atlasUpload.Kind = OverlayAtlasUpdateKind::kUpdate;
    const auto failed = present();
    ASSERT_FALSE(failed);
    EXPECT_EQ(session.DeviceLostError(), failed.error());
    EXPECT_FALSE(session.Close());
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kFirstSurface, window, kSize));
    const auto outdated = present();
    ASSERT_FALSE(outdated);
    EXPECT_EQ(GetRendererCause(outdated.error()), RendererError::kInvalidReference);

    atlasUpload.Kind = OverlayAtlasUpdateKind::kCreate;
    atlasUpload.Texture.DeviceGeneration = session.OverlayDeviceGeneration();
    EXPECT_NE(atlasUpload.Texture.DeviceGeneration, atlas.DeviceGeneration);
    EXPECT_EQ(present(), FrameResult::kPresentRequested);
}

TEST(VulkanOverlayPresent, AtlasReleaseWaitsForFence)
{
    AtlasReleaseProbe probe;
    const ScopedAtlasReleaseProbe scoped{probe};
    AtlasFrameBackend backend;
    auto& overlay = backend.GetOverlay();
    constexpr OverlayTextureId kAtlas{.DeviceGeneration = 7, .Value = 1};
    Texture original{};
    Texture rejected{};
    Texture replacement{};
    Texture aborted{};
    DescriptorSet originalSet{};
    DescriptorSet rejectedSet{};
    DescriptorSet replacementSet{};
    DescriptorSet abortedSet{};
    const OverlayDraw empty{};
    const FrameDraw draw{.Overlay = &empty};
    bool rebuild{};
    const auto complete = [&](VkResult result)
    { return CompleteVulkanOverlayPresent(result, Status{}, rebuild, [&] noexcept { overlay.Publish(); }); };

    ForgeOverlayTestAccess::Stage(overlay, kAtlas, original, originalSet);
    ASSERT_EQ(complete(VK_SUCCESS), PresentResult::kRequested);
    ForgeOverlayTestAccess::Stage(overlay, kAtlas, rejected, rejectedSet);
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(overlay, kAtlas), &rejectedSet);
    ASSERT_EQ(complete(VK_ERROR_OUT_OF_DATE_KHR), PresentResult::kReattach);
    EXPECT_EQ(ForgeOverlayTestAccess::Published(overlay, kAtlas), &original);

    probe.FenceWait = VK_TIMEOUT;
    const auto timedOut = backend.PrepareDraw(draw);
    EXPECT_TRUE(probe.Released.empty());
    ASSERT_FALSE(timedOut);
    EXPECT_EQ(GetRendererCause(timedOut.error()), RendererError::kNativeFailure);
    EXPECT_EQ(timedOut.error().Native(), (NativeErrorCode{.Source = kVkResultSource, .Value = VK_TIMEOUT}));

    probe.FenceWait = VK_SUCCESS;
    ASSERT_TRUE(backend.PrepareDraw(draw));
    EXPECT_EQ(probe.Released, (std::vector<const void*>{&rejectedSet, &rejected}));
    EXPECT_EQ(ForgeOverlayTestAccess::Published(overlay, kAtlas), &original);
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(overlay, kAtlas), &originalSet);

    ForgeOverlayTestAccess::Stage(overlay, kAtlas, replacement, replacementSet);
    EXPECT_EQ(ForgeOverlayTestAccess::Published(overlay, kAtlas), &original);
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(overlay, kAtlas), &replacementSet);
    ASSERT_EQ(complete(VK_SUBOPTIMAL_KHR), PresentResult::kRequested);
    EXPECT_TRUE(rebuild);
    EXPECT_EQ(ForgeOverlayTestAccess::Published(overlay, kAtlas), &replacement);
    EXPECT_EQ(probe.Released, (std::vector<const void*>{&rejectedSet, &rejected}));

    probe.FenceWait = VK_TIMEOUT;
    EXPECT_FALSE(backend.PrepareDraw(draw));
    EXPECT_EQ(probe.Released, (std::vector<const void*>{&rejectedSet, &rejected}));
    EXPECT_EQ(probe.WaitCalls, 3U);

    probe.FenceQuery = VK_SUCCESS;
    ASSERT_TRUE(backend.PrepareDraw(draw));
    EXPECT_EQ(probe.WaitCalls, 3U);
    EXPECT_EQ(probe.Released, (std::vector<const void*>{&rejectedSet, &rejected, &originalSet, &original}));
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(overlay, kAtlas), &replacementSet);

    ForgeOverlayTestAccess::Stage(overlay, kAtlas, aborted, abortedSet);
    probe.FenceQuery = VK_NOT_READY;
    probe.FenceWait = VK_ERROR_DEVICE_LOST;
    const auto lost = backend.PrepareDraw(draw);
    ASSERT_FALSE(lost);
    EXPECT_EQ(GetRendererStage(lost.error()), RendererStage::kSubmit);
    EXPECT_EQ(GetRendererCause(lost.error()), RendererError::kDeviceLost);
    EXPECT_EQ(lost.error().Native(), (NativeErrorCode{.Source = kVkResultSource, .Value = VK_ERROR_DEVICE_LOST}));
    EXPECT_EQ(probe.Released, (std::vector<const void*>{&rejectedSet, &rejected, &originalSet, &original}));

    Renderer device{};
    overlay.Close(device);
    const std::vector<const void*> releasedOnClose{
        &rejectedSet, &rejected, &originalSet, &original, &abortedSet, &aborted, &replacementSet, &replacement,
    };
    EXPECT_EQ(probe.Released, releasedOnClose);
}

void ExpectQueueDrainError(const auto& result, VkResult native,
                           RendererError cause = RendererError::kSurfaceRetirementPending)
{
    ASSERT_FALSE(result);
    EXPECT_EQ(GetRendererStage(result.error()), RendererStage::kDrain);
    EXPECT_EQ(GetRendererCause(result.error()), cause);
    EXPECT_EQ(result.error().Native(), (NativeErrorCode{.Source = kVkResultSource, .Value = native}));
}

TEST(VulkanOverlayPresent, OutOfDateRetriesBothQueuesBeforeReleasingSurface)
{
    AtlasReleaseProbe probe;
    const ScopedAtlasReleaseProbe scoped{probe};
    Texture original{};
    Texture rejected{};
    DescriptorSet originalSet{};
    DescriptorSet rejectedSet{};
    auto fixture = std::make_unique<SurfaceRetirementBackend>();
    auto& backend = *fixture;
    auto session = RendererSessionTestAccess::Make(std::move(fixture));
    const NativeSurface window{WaylandSurface{}};
    constexpr SurfaceId kFirstSurface{1};
    constexpr SurfaceId kSecondSurface{2};
    constexpr PixelSize kSize{.Width = 640, .Height = 480};
    constexpr LinearColor kClear{.R = 0.F, .G = 0.F, .B = 0.F, .A = 1.F};
    probe.PresentQueue = backend.PresentHandle();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kFirstSurface, window, kSize));
    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    ForgeOverlayTestAccess::Stage(backend.GetOverlay(), atlas, original, originalSet);
    ASSERT_EQ(session.Present(kClear), FrameResult::kPresentRequested);
    ForgeOverlayTestAccess::Stage(backend.GetOverlay(), atlas, rejected, rejectedSet);

    backend.InjectPresent(VK_ERROR_OUT_OF_DATE_KHR);
    probe.GraphicsIdle = VK_ERROR_OUT_OF_HOST_MEMORY;
    ExpectQueueDrainError(session.Present(kClear), probe.GraphicsIdle);
    EXPECT_EQ(backend.Presents(), 2U);
    EXPECT_TRUE(probe.Released.empty());
    EXPECT_EQ(probe.RetirementEvents, (std::vector<const void*>{backend.GraphicsHandle()}));
    const auto prematureAttach = session.Attach(kSecondSurface, window, kSize);
    ASSERT_FALSE(prematureAttach);
    EXPECT_EQ(GetRendererCause(prematureAttach.error()), RendererError::kBusy);

    probe.RetirementEvents.clear();
    probe.GraphicsIdle = VK_SUCCESS;
    probe.PresentIdle = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    ExpectQueueDrainError(session.Present(kClear), probe.PresentIdle);
    EXPECT_EQ(backend.Presents(), 2U);
    EXPECT_TRUE(probe.Released.empty());
    EXPECT_EQ(probe.RetirementEvents, (std::vector<const void*>{backend.GraphicsHandle(), backend.PresentHandle()}));

    probe.RetirementEvents.clear();
    probe.PresentIdle = VK_SUCCESS;
    ASSERT_EQ(session.Present(kClear), FrameResult::kReattach);
    const std::vector<const void*> retired{
        backend.GraphicsHandle(),
        backend.PresentHandle(),
        &rejectedSet,
        &rejected,
        backend.SwapChainResource(),
        backend.PresentReadyResource(),
        backend.AvailableResource(),
    };
    EXPECT_EQ(probe.RetirementEvents, retired);
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(backend.GetOverlay(), atlas), &originalSet);
    ASSERT_TRUE(session.Attach(kSecondSurface, window, kSize));
    EXPECT_EQ(session.Present(kClear), FrameResult::kPresentRequested);

    probe.RetirementEvents.clear();
    probe.PresentIdle = VK_ERROR_DEVICE_LOST;
    ExpectQueueDrainError(session.Detach(kSecondSurface), VK_ERROR_DEVICE_LOST, RendererError::kDeviceLost);
    const std::vector<const void*> lost{
        backend.GraphicsHandle(),       backend.PresentHandle(),     backend.SwapChainResource(),
        backend.PresentReadyResource(), backend.AvailableResource(),
    };
    EXPECT_EQ(probe.RetirementEvents, lost);
    ExpectQueueDrainError(session.Close(), VK_ERROR_DEVICE_LOST, RendererError::kDeviceLost);
}

TEST(VulkanOverlayPresent, SuboptimalDefersRetirementAndCloseCanRetry)
{
    AtlasReleaseProbe probe;
    const ScopedAtlasReleaseProbe scoped{probe};
    Texture original{};
    Texture replacement{};
    DescriptorSet originalSet{};
    DescriptorSet replacementSet{};
    auto fixture = std::make_unique<SurfaceRetirementBackend>();
    auto& backend = *fixture;
    auto session = RendererSessionTestAccess::Make(std::move(fixture));
    const NativeSurface window{WaylandSurface{}};
    constexpr PixelSize kSize{.Width = 640, .Height = 480};
    constexpr LinearColor kClear{.R = 0.F, .G = 0.F, .B = 0.F, .A = 1.F};
    probe.PresentQueue = backend.PresentHandle();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(SurfaceId{1}, window, kSize));
    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    ForgeOverlayTestAccess::Stage(backend.GetOverlay(), atlas, original, originalSet);
    ASSERT_EQ(session.Present(kClear), FrameResult::kPresentRequested);
    ForgeOverlayTestAccess::Stage(backend.GetOverlay(), atlas, replacement, replacementSet);

    backend.InjectPresent(VK_SUBOPTIMAL_KHR);
    EXPECT_EQ(session.Present(kClear), FrameResult::kPresentRequested);
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(backend.GetOverlay(), atlas), &replacementSet);
    EXPECT_TRUE(probe.RetirementEvents.empty());

    probe.PresentIdle = VK_ERROR_OUT_OF_HOST_MEMORY;
    ExpectQueueDrainError(session.Present(kClear), probe.PresentIdle);
    EXPECT_EQ(backend.Presents(), 2U);
    EXPECT_TRUE(probe.Released.empty());
    EXPECT_EQ(probe.RetirementEvents, (std::vector<const void*>{backend.GraphicsHandle(), backend.PresentHandle()}));

    probe.RetirementEvents.clear();
    probe.PresentIdle = VK_SUCCESS;
    ASSERT_EQ(session.Present(kClear), FrameResult::kReattach);
    const std::vector<const void*> reattached{
        backend.GraphicsHandle(),
        backend.PresentHandle(),
        &originalSet,
        &original,
        backend.SwapChainResource(),
        backend.PresentReadyResource(),
        backend.AvailableResource(),
    };
    EXPECT_EQ(probe.RetirementEvents, reattached);
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(backend.GetOverlay(), atlas), &replacementSet);
    ASSERT_TRUE(session.Attach(SurfaceId{2}, window, kSize));

    probe.Released.clear();
    probe.PresentIdle = VK_ERROR_OUT_OF_HOST_MEMORY;
    ExpectQueueDrainError(session.Close(), probe.PresentIdle);
    EXPECT_TRUE(probe.Released.empty());
    EXPECT_EQ(ForgeOverlayTestAccess::DrawBinding(backend.GetOverlay(), atlas), &replacementSet);
    auto other = RendererSessionTestAccess::Make(std::make_unique<FakeFrameBackend>());
    const auto busy = other.Open();
    ASSERT_FALSE(busy);
    EXPECT_EQ(GetRendererCause(busy.error()), RendererError::kBusy);

    probe.RetirementEvents.clear();
    probe.RecoverPresentIdle = true;
    EXPECT_TRUE(app::detail::CloseRendererWithSurface(session));
    const std::vector<const void*> retired{
        backend.GraphicsHandle(),
        backend.PresentHandle(),
        backend.GraphicsHandle(),
        backend.PresentHandle(),
        backend.SwapChainResource(),
        backend.PresentReadyResource(),
        backend.AvailableResource(),
        &replacementSet,
        &replacement,
    };
    EXPECT_EQ(probe.RetirementEvents, retired);
    EXPECT_TRUE(other.Open());
    EXPECT_TRUE(other.Close());
}
} // namespace

// 只在安装探针时拦截销毁，其余调用交还给 Forge。
// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C" void __real_removeDescriptorSet(Renderer*, DescriptorSet*);
extern "C" void __real__Z14removeResourceP7Texture(Texture*);
extern "C" void __real_removeSwapChain(Renderer*, SwapChain*);
extern "C" void __real_exitSemaphore(Renderer*, Semaphore*);

extern "C" void __wrap_removeDescriptorSet(Renderer* renderer, DescriptorSet* descriptors)
{
    if (gAtlasProbe != nullptr)
    {
        gAtlasProbe->RecordRelease(descriptors);
        return;
    }
    __real_removeDescriptorSet(renderer, descriptors);
}

extern "C" void __wrap__Z14removeResourceP7Texture(Texture* image)
{
    if (gAtlasProbe != nullptr)
    {
        gAtlasProbe->RecordRelease(image);
        return;
    }
    __real__Z14removeResourceP7Texture(image);
}

extern "C" void __wrap_removeSwapChain(Renderer* renderer, SwapChain* chain)
{
    if (gAtlasProbe != nullptr)
    {
        gAtlasProbe->RecordRelease(chain);
        return;
    }
    __real_removeSwapChain(renderer, chain);
}

extern "C" void __wrap_exitSemaphore(Renderer* renderer, Semaphore* semaphore)
{
    if (gAtlasProbe != nullptr)
    {
        gAtlasProbe->RecordRelease(semaphore);
        return;
    }
    __real_exitSemaphore(renderer, semaphore);
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
} // namespace pg::renderer::detail
