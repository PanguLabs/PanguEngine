#pragma once

#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <PanguAssetExport.h>
#include <cstddef>

namespace pg::asset
{
inline constexpr module::ModuleId kAssetModuleId{
    .Bytes =
        {
            std::byte{0x3b},
            std::byte{0x0f},
            std::byte{0xd8},
            std::byte{0x4f},
            std::byte{0x6e},
            std::byte{0x26},
            std::byte{0x46},
            std::byte{0x85},
            std::byte{0x89},
            std::byte{0xaf},
            std::byte{0x25},
            std::byte{0x00},
            std::byte{0xe5},
            std::byte{0x6a},
            std::byte{0xd8},
            std::byte{0x39},
        },
};

[[nodiscard]] PG_ASSET_API const module::ModuleDefinition* QueryAssetModule() noexcept;
} // namespace pg::asset
