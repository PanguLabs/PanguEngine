#pragma once

#include "DerivedDataKey.h"

#include <cstddef>
#include <span>

namespace pg::ddc
{
[[nodiscard]] ContentHash ComputeSha256(std::span<const std::byte> bytes);
} // namespace pg::ddc
