#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <OriginGame_OriginEditorExport.h>
#include <cstddef>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::OriginEditor
{
inline constexpr module::ModuleId kModuleId{
    .Bytes =
        {
            std::byte{0xbe},
            std::byte{0x53},
            std::byte{0xa5},
            std::byte{0x16},
            std::byte{0x6c},
            std::byte{0x66},
            std::byte{0xe4},
            std::byte{0x84},
            std::byte{0xf0},
            std::byte{0x19},
            std::byte{0xb4},
            std::byte{0x92},
            std::byte{0x5e},
            std::byte{0xea},
            std::byte{0xb0},
            std::byte{0x86},
        },
};
[[nodiscard]] ORIGINGAME_ORIGINEDITOR_API const module::ModuleDefinition* QueryModule() noexcept;
} // namespace pg::project::OriginEditor
