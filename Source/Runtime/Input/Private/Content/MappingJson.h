#pragma once

#include "MappingCodec.h"
#include <nlohmann/json.hpp>

namespace pg::input::content
{
[[nodiscard]] std::expected<MappingContext, MappingError> ReadMapping(MappingId id, const nlohmann::json& document);
[[nodiscard]] std::expected<MappingContext, MappingError> ReadSourceMappingV2(MappingId id,
                                                                              const nlohmann::json& document);
[[nodiscard]] nlohmann::json WriteBinding(const Binding& binding);
} // namespace pg::input::content
