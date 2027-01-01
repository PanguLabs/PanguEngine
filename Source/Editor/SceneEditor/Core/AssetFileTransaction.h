#pragma once
#include "AssetEdits.h"
#include <AssetScan.h>
#include <Result.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pg::editor::detail
{
using EditIdentity = std::array<std::uint64_t, 3>;
struct FileChange
{
    // From 为空时独占新建，To 为空时移入临时备份，均有值时无覆盖移动。
    std::optional<asset_tools::FileRecord> From = std::nullopt;
    std::filesystem::path To{};
    EditIdentity Parent{};
    std::string Bytes;
};

using EditCheckpoint = std::function<bool(std::size_t)>;
[[nodiscard]] pg::Status ApplyWithCheckpoint(EditorAssetIndex& index, SceneWorkspace& workspace,
                                             const AssetEditPlan& plan, const EditCheckpoint& checkpoint);

[[nodiscard]] std::optional<asset_tools::FileRecord> InspectEditFile(const std::filesystem::path& path);
[[nodiscard]] pg::Status NameAvailable(const std::filesystem::path& path);
[[nodiscard]] pg::Status CommitAssetFiles(std::span<const FileChange> changes, const EditCheckpoint& checkpoint,
                                          const std::function<pg::Status()>& verify,
                                          const std::function<bool()>& refresh,
                                          std::vector<std::filesystem::path>& recovery);
} // namespace pg::editor::detail
