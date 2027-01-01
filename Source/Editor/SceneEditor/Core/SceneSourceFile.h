#pragma once
#include <AssetScan.h>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pg::editor::detail
{
using SceneFileIdentity = std::array<std::uint64_t, 3>;
struct SceneVersion
{
    SceneFileIdentity Parent;
    SceneFileIdentity File;
    std::uint64_t Digest{};
    bool operator==(const SceneVersion&) const = default;
};
struct SceneInput
{
    SceneVersion Version;
    std::string Bytes;
};
enum class SceneSaveFailure : std::uint8_t
{
    kChanged,
    kWrite,
};
[[nodiscard]] std::optional<SceneInput> ReadSceneVersion(const std::filesystem::path& path);
[[nodiscard]] std::expected<SceneVersion, SceneSaveFailure>
ReplaceSceneVersion(const std::filesystem::path& path, const SceneVersion& expected, std::string_view bytes,
                    const std::optional<asset_tools::FileRecord>& origin);
} // namespace pg::editor::detail
