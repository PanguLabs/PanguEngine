#pragma once

#include "ForgeSceneResources.h"

#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>

#include <Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>

#include <cstdint>
#include <expected>
#include <limits>

#ifdef Status
#undef Status
#endif

namespace pg::renderer::detail
{
[[nodiscard]] inline Status WaitForVulkanCommandFence(RendererStage stage, VkDevice device, VkFence fence,
                                                      PFN_vkGetFenceStatus getStatus, PFN_vkWaitForFences wait) noexcept
{
    auto result = getStatus(device, fence);
    if (result == VK_NOT_READY)
    {
        result = wait(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
    }
    if (result == VK_SUCCESS)
    {
        return {};
    }
    const auto cause = result == VK_ERROR_DEVICE_LOST ? RendererError::kDeviceLost : RendererError::kNativeFailure;
    return std::unexpected(
        MakeRendererError(stage, cause, NativeErrorCode{.Source = kVkResultSource, .Value = result}));
}
} // namespace pg::renderer::detail
