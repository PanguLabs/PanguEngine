#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <X2Game_X2GameExport.h>
#include <cstddef>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::X2Game
{
inline constexpr module::ModuleId kModuleId{
    .Bytes =
        {
            std::byte{0xb3},
            std::byte{0xbe},
            std::byte{0x67},
            std::byte{0x24},
            std::byte{0xd0},
            std::byte{0x14},
            std::byte{0xf7},
            std::byte{0xec},
            std::byte{0xce},
            std::byte{0xe7},
            std::byte{0xf0},
            std::byte{0x8e},
            std::byte{0x6f},
            std::byte{0x68},
            std::byte{0xec},
            std::byte{0xa2},
        },
};
[[nodiscard]] X2GAME_X2GAME_API const module::ModuleDefinition* QueryModule() noexcept;
} // namespace pg::project::X2Game
