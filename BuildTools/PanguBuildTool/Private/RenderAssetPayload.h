#pragma once

#include <filesystem>
#include <string_view>

namespace pg::build
{
[[nodiscard]] bool HasCompleteRenderAssetPayload(const std::filesystem::path& candidate, std::string_view kind,
                                                 const std::filesystem::path& outputs = {});
} // namespace pg::build
