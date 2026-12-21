#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <PanguWindowExport.h>
#include <cstddef>

namespace pg::window
{
inline constexpr module::ModuleId kWindowModuleId{
    .Bytes =
        {
            std::byte{0x6e},
            std::byte{0x99},
            std::byte{0x32},
            std::byte{0x9f},
            std::byte{0x57},
            std::byte{0x2e},
            std::byte{0x46},
            std::byte{0x90},
            std::byte{0x99},
            std::byte{0xa0},
            std::byte{0x95},
            std::byte{0xb5},
            std::byte{0x7e},
            std::byte{0x07},
            std::byte{0x93},
            std::byte{0x9b},
        },
};

[[nodiscard]] PG_WINDOW_API const module::ModuleDefinition* QueryWindowModule() noexcept;
} // namespace pg::window
