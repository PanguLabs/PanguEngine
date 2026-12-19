#pragma once

#include "MappingCodec.h"
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vector>

namespace pg::input::content
{
// JSON/CBOR 解析器需要带 char_traits 的迭代器。按字符借用原始字节，保留长度和内嵌零。
[[nodiscard]] inline std::string_view AsChars(std::span<const std::byte> bytes) noexcept
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- char 可读任意对象的字节表示。
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[nodiscard]] std::expected<std::vector<std::byte>, MappingError> EncodeRecipe(const MappingContext& mapping);
[[nodiscard]] std::expected<MappingContext, MappingError> DecodeRecipe(MappingId expected,
                                                                       std::span<const std::byte> bytes);
} // namespace pg::input::content
