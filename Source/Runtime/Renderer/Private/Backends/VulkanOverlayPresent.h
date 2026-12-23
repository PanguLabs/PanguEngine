#pragma once

#include "../FrameBackend.h"
#include "ForgeSceneResources.h"

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>

#include <expected>

#ifdef Status
#undef Status
#endif

struct Queue;
struct QueuePresentDesc;

// Forge 的 Linux 构建树提供此私有结果出口。
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" [[nodiscard]] VkResult panguQueuePresentWithResult(Queue* queue, const QueuePresentDesc* desc);

namespace pg::renderer::detail
{
[[nodiscard]] constexpr bool VulkanPresentAccepted(VkResult result) noexcept
{
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
}

[[nodiscard]] Result<PresentResult> CompleteVulkanOverlayPresent(VkResult result, const Status& health, bool& rebuild,
                                                                 const auto& publish) noexcept
{
    if (result == VK_ERROR_DEVICE_LOST)
    {
        return std::unexpected(MakeRendererError(RendererStage::kSubmit, RendererError::kDeviceLost,
                                                 NativeErrorCode{.Source = kVkResultSource, .Value = result}));
    }
    if (!health)
    {
        return std::unexpected(health.error());
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        return PresentResult::kReattach;
    }
    if (!VulkanPresentAccepted(result))
    {
        return std::unexpected(MakeRendererError(RendererStage::kSubmit, RendererError::kNativeFailure,
                                                 NativeErrorCode{.Source = kVkResultSource, .Value = result}));
    }
    publish();
    rebuild = result == VK_SUBOPTIMAL_KHR;
    return PresentResult::kRequested;
}
} // namespace pg::renderer::detail
