#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace pg::build
{
[[nodiscard]] std::expected<void, std::string>
PreflightRenderAssetDeployment(const std::filesystem::path& root, const std::filesystem::path& outputs,
                               const std::filesystem::path& verifiedOwners);
[[nodiscard]] std::expected<void, std::string> RetireRenderAsset(const std::filesystem::path& root,
                                                                 const std::filesystem::path& key);
[[nodiscard]] std::expected<void, std::string> CheckRenderAssetDestination(const std::filesystem::path& root,
                                                                           const std::filesystem::path& key,
                                                                           const std::filesystem::path& outputs);
} // namespace pg::build
