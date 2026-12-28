#pragma once

#include "NativeFramework.h"

#include <nlohmann/json_fwd.hpp>
#include <span>
#include <vector>

namespace pg::build
{
[[nodiscard]] nlohmann::json NativeFrameworkDocument(std::span<const NativeFrameworkLayout> frameworks);
[[nodiscard]] ddc::Result<std::vector<NativeFrameworkLayout>> ReadNativeFrameworkDocument(const nlohmann::json& value);
} // namespace pg::build
