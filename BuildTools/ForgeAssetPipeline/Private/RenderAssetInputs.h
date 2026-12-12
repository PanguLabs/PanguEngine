#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace pg::build
{
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
ReadRenderAssetInputs(const std::filesystem::path& root, const std::filesystem::path& key,
                      const std::filesystem::path& stagingDirectory = {});
[[nodiscard]] std::expected<void, std::string> StageRenderTexture(const std::filesystem::path& source,
                                                                  const std::filesystem::path& destination);
} // namespace pg::build
