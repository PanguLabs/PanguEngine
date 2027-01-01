#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace pg::build
{
[[nodiscard]] std::expected<void, std::string> PreflightRawResources(const std::filesystem::path& root,
                                                                     const std::filesystem::path& outputs,
                                                                     const std::filesystem::path& verifiedOwners,
                                                                     const std::filesystem::path& requiredRetirements,
                                                                     const std::filesystem::path& rawSpellingProbe);

struct RawResourceRetirement
{
    std::filesystem::path Root;
    std::filesystem::path Owned;
    std::filesystem::path Copies;
    std::filesystem::path Records;
    std::filesystem::path Backup;
};

[[nodiscard]] std::expected<void, std::string> RetireRawResources(const RawResourceRetirement& retirement);
} // namespace pg::build
