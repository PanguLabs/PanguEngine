#pragma once

#include <Error.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::editor
{
enum class AssetKind : std::uint8_t
{
    kScene,
    kPrefab,
    kMesh,
    kTexture,
};

struct DeclaredAsset
{
    std::string Key;
    AssetKind Kind{};
};

struct AssetEntry
{
    std::string Key;
    AssetKind Kind{};
    bool Exists{};
    scene::AssetId Id;
};

enum class AssetIssueReason : std::uint8_t
{
    kInvalidPath,
    kOutsideRoot,
    kMissing,
    kUnreadable,
    kInvalidDocument,
    kDuplicateIdentity,
    kNotScene,
};

struct AssetIssue
{
    AssetIssueReason Reason{};
    scene::AssetId Id{};
    std::vector<std::string> Paths;
    std::optional<NativeErrorCode> Native;
};

class EditorAssetIndex
{
public:
    [[nodiscard]] pg::Status Refresh(const std::filesystem::path& assetRoot, std::span<const DeclaredAsset> declared);
    // 交互宿主启动时确认实体项目目录，之后使用同一目录校验 Assets。
    [[nodiscard]] static std::expected<std::filesystem::path, AssetIssue>
    ResolveProjectAssets(const std::filesystem::path& projectRoot);
    [[nodiscard]] std::expected<void, AssetIssue> RefreshProject(const std::filesystem::path& projectRoot,
                                                                 std::span<const DeclaredAsset> declared);
    [[nodiscard]] std::expected<scene::AssetId, AssetIssue> FindScene(std::string_view key) const;
    [[nodiscard]] const AssetEntry* FindEntry(std::string_view key) const noexcept;
    [[nodiscard]] std::vector<AssetEntry> Search(std::string_view query) const;

    // 借用的结果在下一次成功刷新前有效。
    [[nodiscard]] std::span<const AssetEntry> Entries() const noexcept { return IndexedEntries; }
    [[nodiscard]] std::span<const AssetIssue> Issues() const noexcept { return IndexedIssues; }

private:
    friend class SceneDocumentSession;
    [[nodiscard]] static std::expected<std::filesystem::path, AssetIssue>
    ResolveDocumentPath(const std::filesystem::path& assetRoot, std::string_view key);
    [[nodiscard]] pg::Status Scan(const std::filesystem::path& root, std::span<const DeclaredAsset> declared);

    std::vector<AssetEntry> IndexedEntries;
    std::vector<AssetIssue> IndexedIssues;
};
} // namespace pg::editor
