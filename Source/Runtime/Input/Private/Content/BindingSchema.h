#pragma once

#include "MappingCodec.h"

namespace pg::input::content
{
[[nodiscard]] MappingError MakeMappingError(MappingId id, std::optional<std::size_t> index, std::string_view field,
                                            std::string_view reason);
[[nodiscard]] std::optional<BindingControl> FindControl(std::string_view name);
[[nodiscard]] std::string_view ControlName(const BindingControl& control);
} // namespace pg::input::content
