#pragma once

#include <SceneContentTypes.h>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace pg::build::project
{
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

[[nodiscard]] std::expected<std::string, std::string>
DiscoverProjectsJson(const std::filesystem::path& engineRoot,
                     const std::optional<std::filesystem::path>& projectSelection);
} // namespace pg::build::project
