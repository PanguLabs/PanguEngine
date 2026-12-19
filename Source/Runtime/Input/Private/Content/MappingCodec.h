#pragma once

#include <InputMapping.h>

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace pg::input::content
{
struct MappingError
{
    MappingId Id;
    std::string FieldPath;
    std::optional<std::size_t> BindingIndex;
    std::string Reason;
};

[[nodiscard]] std::expected<MappingContext, MappingError> DecodeSource(MappingId id, std::string_view json);
[[nodiscard]] std::expected<void, MappingError> Validate(const MappingContext& mapping);
} // namespace pg::input::content
