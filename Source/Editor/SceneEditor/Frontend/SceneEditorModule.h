#pragma once

#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <cstddef>

namespace pg::editor
{
inline constexpr module::ModuleId kSceneEditorModuleId{
    .Bytes = {std::byte{0x70}, std::byte{0x67}, std::byte{0x2e}, std::byte{0x65}, std::byte{0x64}, std::byte{0x69},
              std::byte{0x74}, std::byte{0x6f}, std::byte{0x72}, std::byte{0x2e}, std::byte{0x73}, std::byte{0x63},
              std::byte{0x65}, std::byte{0x6e}, std::byte{0x65}, std::byte{0x01}},
};
inline constexpr module::DeclarationId kSceneEditorRenderBridge{.Bytes = kSceneEditorModuleId.Bytes};

[[nodiscard]] const module::ModuleDefinition* QuerySceneEditorModule() noexcept;
} // namespace pg::editor
