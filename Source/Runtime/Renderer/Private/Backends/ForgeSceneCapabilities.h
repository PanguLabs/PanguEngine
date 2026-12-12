#pragma once

#include "../SceneDrawData.h"
#include <RendererTypes.h>
#include <Result.h>

#include <cstdint>
#include <cstdio>
#include <expected>
#include <initializer_list>
#include <limits>
#include <optional>
#include <print>
#include <string_view>

namespace pg::renderer::detail
{
struct SceneCapability
{
    std::string_view Name;
    std::uint64_t Required;
    std::uint64_t Actual;
};

[[nodiscard]] inline Status
RequireSceneCapabilities(std::string_view backend, std::initializer_list<SceneCapability> capabilities,
                         RendererError cause = RendererError::kPresentationUnavailable) noexcept
{
    for (const auto& capability : capabilities)
    {
        if (capability.Actual < capability.Required)
        {
            std::println(stderr, "Renderer TVB2 {}: {} required={} actual={}", backend, capability.Name,
                         capability.Required, capability.Actual);
            return std::unexpected(MakeRendererError(RendererStage::kSubmit, cause));
        }
    }
    return {};
}

[[nodiscard]] inline Status CheckSceneFrameSize(std::string_view backend, std::uint64_t pixels, std::uint64_t binWords,
                                                std::optional<std::uint32_t> storageRange = std::nullopt) noexcept
{
    constexpr auto kMaxBytes = std::numeric_limits<std::uint32_t>::max();
    const auto encoded = RequireSceneCapabilities(
        backend,
        {
            {.Name = "nonempty render target (pixels)", .Required = 1, .Actual = pixels},
            {.Name = "32-bit visibility buffer (pixels)", .Required = pixels, .Actual = kMaxBytes / 8},
            {.Name = "32-bit bin buffer (words)", .Required = binWords, .Actual = (kMaxBytes / 4) - 1},
        },
        RendererError::kInvalidVertex);
    if (!encoded || !storageRange)
    {
        return encoded;
    }
    // 先验证编码上限再换算字节数，bin 的绑定范围向上对齐到八字节。
    return RequireSceneCapabilities(
        backend,
        {
            {.Name = "maxStorageBufferRange (visibility bytes)", .Required = pixels * 8, .Actual = *storageRange},
            {
                .Name = "maxStorageBufferRange (bin bytes)",
                .Required = ((binWords + 1) / 2) * 8,
                .Actual = *storageRange,
            },
        },
        RendererError::kInvalidVertex);
}

[[nodiscard]] inline Status CheckVulkanMeshStorageRange(std::string_view backend, std::uint32_t storageRange,
                                                        std::uint64_t indexBytes, std::uint64_t positionBytes,
                                                        std::uint64_t uvBytes) noexcept
{
    return RequireSceneCapabilities(
        backend,
        {
            {.Name = "maxStorageBufferRange (mesh index bytes)", .Required = indexBytes, .Actual = storageRange},
            {.Name = "maxStorageBufferRange (mesh position bytes)", .Required = positionBytes, .Actual = storageRange},
            {.Name = "maxStorageBufferRange (mesh UV bytes)", .Required = uvBytes, .Actual = storageRange},
        },
        RendererError::kInvalidVertex);
}

[[nodiscard]] inline Status RequireVulkanSceneLimits(std::string_view backend, const auto& limits,
                                                     unsigned filterChunkBytes) noexcept
{
    constexpr unsigned kStorageDescriptors = (kSceneBatchCapacity * 3) + 2;
    return RequireSceneCapabilities(
        backend,
        {
            {
                .Name = "maxPerStageDescriptorStorageBuffers",
                .Required = kStorageDescriptors,
                .Actual = limits.maxPerStageDescriptorStorageBuffers,
            },
            {
                .Name = "maxDescriptorSetStorageBuffers",
                .Required = kStorageDescriptors,
                .Actual = limits.maxDescriptorSetStorageBuffers,
            },
            {
                .Name = "maxPerStageDescriptorSampledImages",
                .Required = kSceneBatchCapacity,
                .Actual = limits.maxPerStageDescriptorSampledImages,
            },
            {
                .Name = "maxDescriptorSetSampledImages",
                .Required = kSceneBatchCapacity,
                .Actual = limits.maxDescriptorSetSampledImages,
            },
            {.Name = "maxUniformBufferRange", .Required = filterChunkBytes, .Actual = limits.maxUniformBufferRange},
            {
                .Name = "maxComputeWorkGroupInvocations",
                .Required = kSceneFilterGroupSize,
                .Actual = limits.maxComputeWorkGroupInvocations,
            },
            {
                .Name = "maxComputeWorkGroupSize[0]",
                .Required = kSceneFilterGroupSize,
                .Actual = limits.maxComputeWorkGroupSize[0],
            },
            {
                .Name = "maxPerStageResources",
                .Required = kStorageDescriptors + kSceneBatchCapacity + 2,
                .Actual = limits.maxPerStageResources,
            },
        });
}
} // namespace pg::renderer::detail
