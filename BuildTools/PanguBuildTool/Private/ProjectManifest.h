#pragma once

#include <InputManifest.h>

#include <SceneContentTypes.h>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace pg::build::project
{
[[nodiscard]] std::filesystem::path PackageMemberSpelling(const std::filesystem::path& root,
                                                          const std::filesystem::path& member);

class AssetDirectorySpellings
{
public:
    [[nodiscard]] std::expected<void, std::string> AddParents(const std::filesystem::path& output);

private:
    std::map<std::u32string, std::string> Spellings;
};

struct SceneAssetEntry
{
    scene::AssetId Id;
    scene::DocumentKind Kind;
    std::string Key;
    std::string Member;
};

struct SceneAssetManifest
{
    std::filesystem::path Path;
    std::vector<SceneAssetEntry> Assets;
    std::optional<std::string> Schema;
};

[[nodiscard]] std::expected<SceneAssetManifest, std::string>
ReadSceneAssetManifest(const std::filesystem::path& manifest);

[[nodiscard]] std::expected<input::InputManifest, std::string> ReadInputManifest(const std::filesystem::path& manifest);

[[nodiscard]] std::expected<std::string, std::string>
DiscoverProjectsJson(const std::filesystem::path& engineRoot,
                     const std::optional<std::filesystem::path>& projectSelection, bool assetStage = false);
} // namespace pg::build::project
