#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <X1Game_X1GameExport.h>
#include <cstddef>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::X1Game
{
inline constexpr module::ModuleId kModuleId{
    .Bytes =
        {
            std::byte{0xab},
            std::byte{0x4e},
            std::byte{0xbb},
            std::byte{0x34},
            std::byte{0xf2},
            std::byte{0x89},
            std::byte{0x83},
            std::byte{0xea},
            std::byte{0xf4},
            std::byte{0x16},
            std::byte{0xd3},
            std::byte{0xd8},
            std::byte{0x12},
            std::byte{0x9b},
            std::byte{0x61},
            std::byte{0xd9},
        },
};
[[nodiscard]] X1GAME_X1GAME_API const module::ModuleDefinition* QueryModule() noexcept;
} // namespace pg::project::X1Game
