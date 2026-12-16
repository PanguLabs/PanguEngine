#pragma once

#include <Result.h>
#include <SceneContentTypes.h>

namespace pg::ecs
{
class World;
}

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::OriginGame
{
inline constexpr scene::ComponentId kDoorComponent{.High = 0x6f726967696e2e64, .Low = 1};
inline constexpr scene::ValueTypeId kDoorScalarType{.High = 0x6f726967696e2e64, .Low = 2};
inline constexpr scene::FieldId kDoorTravelField{.High = 0x6f726967696e2e64, .Low = 3};
inline constexpr scene::FieldId kDoorSpeedField{.High = 0x6f726967696e2e64, .Low = 4};

[[nodiscard]] Status PrepareDoorWorld(ecs::World& world) noexcept;
} // namespace pg::project::OriginGame
