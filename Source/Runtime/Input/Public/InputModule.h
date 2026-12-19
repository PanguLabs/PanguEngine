#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <PanguInputExport.h>
#include <cstddef>

namespace pg::input
{
inline constexpr module::ModuleId kInputModuleId{
    .Bytes =
        {
            std::byte{0xa4},
            std::byte{0x69},
            std::byte{0x3c},
            std::byte{0x01},
            std::byte{0x83},
            std::byte{0x46},
            std::byte{0x43},
            std::byte{0xb8},
            std::byte{0xaf},
            std::byte{0x8e},
            std::byte{0x59},
            std::byte{0x13},
            std::byte{0x74},
            std::byte{0x8a},
            std::byte{0x53},
            std::byte{0x9e},
        },
};

[[nodiscard]] PG_INPUT_API const module::ModuleDefinition* QueryInputModule() noexcept;
} // namespace pg::input
