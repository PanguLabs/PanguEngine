#pragma once

#include "AssetRegistryView.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <Error.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::editor
{
namespace detail
{
struct AssetEditAccess;
}
using asset_tools::AssetKind;

enum class AssetBuildState : std::uint8_t
{
    kUnknown,
    kBlocked,
};

struct AssetEntry
{
    std::string Key;
    AssetKind Kind{};
    scene::AssetId Id;
    asset_tools::AssetStatus Status{};
    // 磁盘分析只能确认阻塞原因，成功构建须由宿主另行报告。
    AssetBuildState Build{};
    std::vector<asset_tools::AssetIssue> Issues;
    std::vector<std::string> Tags;
    asset_tools::ImportSettings EffectiveSettings{};
};

struct AssetQuery
{
    std::string Name;
    std::optional<AssetKind> Kind;
    std::optional<asset_tools::AssetStatus> Status;
    std::optional<scene::AssetId> Id;
    std::string Tag;
    std::optional<asset_tools::AssetDomain> Domain;
    bool operator==(const AssetQuery&) const = default;
};

struct AssetRow : AssetEntry
{
    std::optional<asset_tools::AssetDomain> Domain;
    scene::AssetId Previous;
    bool MissingSidecar{};
    std::vector<asset_tools::TextureSizeSetting> SettingsTrace;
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
    [[nodiscard]] pg::Status RefreshAuthor(const asset_tools::AuthorProject& project);
    [[nodiscard]] const asset_tools::AuthorProject* Author() const noexcept { return AuthorView.Author(); }
    [[nodiscard]] const asset_tools::RefreshResult& Disk() const noexcept { return AuthorView.Disk(); }
    [[nodiscard]] std::uint64_t Epoch() const noexcept { return Revision; }
    [[nodiscard]] scene::AssetId PreviousIdentity(std::string_view key) const;
    [[nodiscard]] std::vector<AssetRow> SearchAuthor(const AssetQuery& query) const;
    // 本项目会话中未完成回滚或清理的位置。由作者核实，刷新时保留记录。
    [[nodiscard]] std::span<const std::filesystem::path> RecoveryFiles() const noexcept { return Recovery; }
    void Invalidate() noexcept;

    [[nodiscard]] const AssetEntry* FindEntry(std::string_view key) const noexcept;
    [[nodiscard]] std::vector<AssetEntry> Search(std::string_view query) const;

    // 借用的结果在下一次成功刷新前有效。
    [[nodiscard]] std::span<const AssetEntry> Entries() const noexcept { return IndexedEntries; }

private:
    friend struct detail::AssetEditAccess;
    std::vector<std::filesystem::path> Recovery;
    AssetRegistryView AuthorView;
    std::map<std::string, scene::AssetId, std::less<>> KnownSources;
    std::uint64_t Revision{};
    std::vector<AssetEntry> IndexedEntries;
};
} // namespace pg::editor
