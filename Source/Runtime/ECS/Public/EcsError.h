#pragma once

#include <Error.h>
#include <cstdint>

namespace pg::ecs
{
inline constexpr auto kEcsErrorDomain = ErrorDomainId::Constant<0x70672e656373ULL>();

enum class EcsError : std::uint8_t
{
    kInvalidDeltaTime = 1,
    kWorldStopping = 2,
    kUnsafeScenePoint = 3,
    kInvalidSceneInstance = 4,
    kUnsupportedSceneRecipe = 5,
    kInvalidSceneListener = 6,
    kSceneLimitExceeded = 7,
    kInvalidSceneRecipe = 8,
    kInvalidSceneBinding = 9,
    kInvalidSceneComponent = 10,
    kInvalidEntityRef = 11,
    kSceneObjectNotFound = 12,
    kInvalidSceneHierarchy = 13,
    kSceneTransformCycle = 14,
    kInvalidSceneTransform = 15,
    kScenePoseUnrepresentable = 16,
    kSceneRetained = 17,
    kInvalidSceneResidency = 18,
};

[[nodiscard]] constexpr Error MakeEcsError(EcsError code) noexcept
{
    return {kEcsErrorDomain, static_cast<std::uint32_t>(code)};
}
} // namespace pg::ecs
