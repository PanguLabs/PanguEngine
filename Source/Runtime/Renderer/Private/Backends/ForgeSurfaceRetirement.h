#pragma once

#include <PanguPlatform.h>

#include <Common_3/Graphics/Interfaces/IGraphics.h>

#if PG_PLATFORM_LINUX
#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>
#include <Common_3/Utilities/Interfaces/IThread.h>
#endif

#ifdef Status
#undef Status
#endif

#if PG_PLATFORM_LINUX
#include "ForgeSceneResources.h"

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>
#include <expected>
#endif

#include <span>
#include <utility>

namespace pg::renderer::detail
{
inline void ReleaseForgeSwapChain(Renderer& device, SwapChain*& chain, std::span<Semaphore* const> readyToPresent,
                                  Semaphore*& imageAvailable) noexcept
{
    removeSwapChain(&device, std::exchange(chain, nullptr));
    for (auto* ready : readyToPresent)
    {
        if (ready != nullptr)
        {
            exitSemaphore(&device, ready);
        }
    }
    if (imageAvailable != nullptr)
    {
        exitSemaphore(&device, std::exchange(imageAvailable, nullptr));
    }
}

#if PG_PLATFORM_LINUX
[[nodiscard]] inline Status RetireVulkanSurface(const Queue& graphics, const SwapChain& chain, bool& deviceLost,
                                                PFN_vkQueueWaitIdle wait, const auto& release) noexcept
{
    auto result = VK_SUCCESS;
    if (!deviceLost)
    {
        auto* const present = chain.mVk.pPresentQueue;
        // 复用 Forge 的提交锁，同时保护可能独立的呈现队列。
        acquireMutex(graphics.mVk.pSubmitMutex);
        result = wait(graphics.mVk.pQueue);
        if (result == VK_SUCCESS && present != VK_NULL_HANDLE && present != graphics.mVk.pQueue)
        {
            result = wait(present);
        }
        releaseMutex(graphics.mVk.pSubmitMutex);
        deviceLost = result == VK_ERROR_DEVICE_LOST;
    }
    if (result == VK_SUCCESS || deviceLost)
    {
        release();
    }
    if (result == VK_SUCCESS)
    {
        return {};
    }
    const auto cause = deviceLost ? RendererError::kDeviceLost : RendererError::kNativeFailure;
    return std::unexpected(
        MakeRendererError(RendererStage::kDrain, cause, NativeErrorCode{.Source = kVkResultSource, .Value = result}));
}
#endif
} // namespace pg::renderer::detail
