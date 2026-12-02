#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <OriginGame_OriginGameExport.h>
#include <cstddef>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::OriginGame
{
inline constexpr module::ModuleId kModuleId{
    .Bytes =
        {
            std::byte{0x21},
            std::byte{0xed},
            std::byte{0xda},
            std::byte{0x05},
            std::byte{0x4e},
            std::byte{0x9b},
            std::byte{0xe2},
            std::byte{0x60},
            std::byte{0x4f},
            std::byte{0x98},
            std::byte{0xbf},
            std::byte{0xb0},
            std::byte{0x2c},
            std::byte{0x32},
            std::byte{0x72},
            std::byte{0xc1},
        },
};
[[nodiscard]] ORIGINGAME_ORIGINGAME_API const module::ModuleDefinition* QueryModule() noexcept;
} // namespace pg::project::OriginGame
