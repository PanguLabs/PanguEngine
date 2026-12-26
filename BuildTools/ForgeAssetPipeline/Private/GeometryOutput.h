#pragma once

#include <expected>
#include <filesystem>
#include <string_view>

namespace pg::build
{
// 只用于尚未发布、由调用方独占的转换候选。
[[nodiscard]] std::expected<void, std::string_view> ValidateGeometry(const std::filesystem::path& candidate);
} // namespace pg::build
