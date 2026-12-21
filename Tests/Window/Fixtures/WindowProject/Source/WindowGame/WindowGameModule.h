#pragma once
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <WindowProject_WindowGameExport.h>
#include <cstddef>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间与清单一致。
namespace pg::project::WindowGame
{
inline constexpr module::ModuleId kModuleId{.Bytes = {std::byte{0xaf}, std::byte{0x16}}};
[[nodiscard]] WINDOWPROJECT_WINDOWGAME_API const module::ModuleDefinition* QueryModule() noexcept;
} // namespace pg::project::WindowGame
