#pragma once

#include <InputAction.h>

// NOLINTNEXTLINE(readability-identifier-naming) -- 与项目模块命名空间一致。
namespace pg::project::OriginGame
{
inline constexpr input::Action<bool, input::Behavior::kState> kInteract{"OriginGame.Interact"};
} // namespace pg::project::OriginGame
