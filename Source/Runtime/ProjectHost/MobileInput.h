#pragma once

#include <ModuleError.h>
#include <Result.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>

namespace pg::project
{
[[nodiscard]] inline Status ReadMobileInputBytes(std::span<std::byte> remaining, const auto& read)
{
    while (!remaining.empty())
    {
        constexpr auto kReadChunk = std::size_t{64} * 1024U;
        const auto chunk = remaining.first(std::min(remaining.size(), kReadChunk));
        const auto count = read(chunk);
        if (count <= 0 || std::cmp_greater(count, chunk.size()))
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        remaining = remaining.subspan(static_cast<std::size_t>(count));
    }
    return {};
}

[[nodiscard]] inline Result<std::vector<std::byte>> ReadMobilePackageMember(std::int64_t length, std::uint64_t limit,
                                                                            const auto& read)
{
    const auto invalid = std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    std::vector<std::byte> bytes;
    if (length < 0 || std::cmp_greater(length, std::min<std::uint64_t>(limit, bytes.max_size())))
    {
        return invalid;
    }
    bytes.resize(static_cast<std::size_t>(length));
    std::array<std::byte, 1> extra{};
    if (!ReadMobileInputBytes(bytes, read) || read(extra) != 0)
    {
        return invalid;
    }
    return bytes;
}
} // namespace pg::project
