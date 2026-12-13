#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace pg::build
{
[[nodiscard]] std::expected<void, std::string>
PreflightRenderAssetDeployment(const std::filesystem::path& root, const std::filesystem::path& outputs,
                               const std::filesystem::path& verifiedOwners,
                               const std::filesystem::path& requiredRetirements = {},
                               const std::filesystem::path& rawSpellingProbe = {});
[[nodiscard]] std::expected<void, std::string> RetireRenderAsset(const std::filesystem::path& root,
                                                                 const std::filesystem::path& key);
[[nodiscard]] std::expected<void, std::string> CheckRenderAssetDestination(const std::filesystem::path& root,
                                                                           const std::filesystem::path& key,
                                                                           const std::filesystem::path& outputs,
                                                                           const std::filesystem::path& candidate,
                                                                           std::string_view kind);

struct SceneAssetCache
{
    std::filesystem::path Root;
    std::filesystem::path State;
    std::filesystem::path Member;
    std::string Id;
};

[[nodiscard]] std::expected<void, std::string> PublishSceneAssetCache(const SceneAssetCache& cache);

struct RenderAssetRetirementSet
{
    std::filesystem::path Root;
    std::filesystem::path Owned;
    std::filesystem::path Copies;
    std::filesystem::path Records;
    std::filesystem::path Backup;
    std::string Mode;
};

[[nodiscard]] std::expected<void, std::string> RetireRenderAssetSet(const RenderAssetRetirementSet& retirement);
} // namespace pg::build
