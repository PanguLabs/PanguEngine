#pragma once

#include <InputAction.h>
#include <ModuleDescriptor.h>

namespace pg::input::test
{
inline constexpr module::ModuleId kGameId{.Bytes = {std::byte{0xaa}}};
inline constexpr module::ModuleId kPluginId{.Bytes = {std::byte{0xbb}}};
inline constexpr Action<bool, Behavior::kState> kGameAction{"Game.Interact"};
inline constexpr Action<bool, Behavior::kState> kPluginAction{"Plugin.Fire"};
inline constexpr Action<Axis2, Behavior::kDelta> kReplacementAction{"Plugin.Fire"};
const module::ModuleDefinition* QueryPlugin() noexcept;
const module::ModuleDefinition* QueryReplacement() noexcept;
} // namespace pg::input::test
