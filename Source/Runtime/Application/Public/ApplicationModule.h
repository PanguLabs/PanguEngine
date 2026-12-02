#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <PanguApplicationExport.h>

#include <cstddef>

namespace pg::app
{
inline constexpr module::ModuleId kApplicationModuleId{
    .Bytes =
        {
            std::byte{0xbb},
            std::byte{0xcd},
            std::byte{0x51},
            std::byte{0xde},
            std::byte{0xf0},
            std::byte{0xf2},
            std::byte{0x48},
            std::byte{0xca},
            std::byte{0xa9},
            std::byte{0x74},
            std::byte{0x83},
            std::byte{0x02},
            std::byte{0x33},
            std::byte{0x45},
            std::byte{0x46},
            std::byte{0x77},
        },
};

[[nodiscard]] PG_APPLICATION_API const module::ModuleDefinition* QueryApplicationModule() noexcept;
} // namespace pg::app
