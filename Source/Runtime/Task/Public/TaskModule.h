#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <PanguTaskExport.h>
#include <cstddef>

namespace pg::task
{
inline constexpr module::ModuleId kTaskModuleId{
    .Bytes =
        {
            std::byte{0x5c},
            std::byte{0x64},
            std::byte{0xa2},
            std::byte{0x66},
            std::byte{0x12},
            std::byte{0x5e},
            std::byte{0x42},
            std::byte{0x88},
            std::byte{0xb3},
            std::byte{0x24},
            std::byte{0x35},
            std::byte{0xf9},
            std::byte{0x30},
            std::byte{0x68},
            std::byte{0xfe},
            std::byte{0x37},
        },
};

[[nodiscard]] PG_TASK_API const module::ModuleDefinition* QueryTaskModule() noexcept;
} // namespace pg::task
