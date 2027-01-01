#pragma once

#include <AssetDrop.h>
#include <AssetEdits.h>
#include <AssetIdentity.h>
#include <AssetScan.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pg::editor
{
inline constexpr const char* kAssetPayload = "PanguAsset";

struct AssetSelection
{
    std::string Key;
    asset_tools::AssetId Id{};
    void Refresh(const EditorAssetIndex& index);
};

enum class AssetEditOutcome : std::uint8_t
{
    kCommitted,
    kFailed,
    kCancelled,
};

struct AssetEditResult
{
    std::string Key;
    AssetEditOutcome Outcome{};
    asset_tools::AssetId Id{};
    std::string Reason;
};

// 仅编辑线程使用。每个 Pump 同步完成一个事务或停在待复核的路径列表。
class AssetBrowser
{
public:
    void ArmDrag(std::optional<AssetDrag> drag);
    [[nodiscard]] std::uint64_t DragToken() const noexcept { return Drag ? Token : 0; }
    [[nodiscard]] std::optional<AssetDrag> TakeDrag(std::uint64_t token);
    void Queue(std::span<const AssetEdit> entries);
    // 从面板入队时绑定作者看到的源及伴随文件，防止后续刷新对同键的替代文件套用旧决定。
    void Queue(std::span<const AssetEdit> entries, const EditorAssetIndex& index);
    void Confirm();
    [[nodiscard]] bool ReadyToConfirm() const;
    void Cancel();
    void Pump(EditorAssetIndex& index, SceneWorkspace& workspace);
    [[nodiscard]] bool ConfirmPaths(std::span<const AssetPathUse> reviewed);
    [[nodiscard]] std::span<const AssetPathUse> PathUses() const noexcept { return Paths; }
    [[nodiscard]] std::span<const AssetEdit> Pending() const noexcept { return std::span{Entries}.subspan(Next); }
    [[nodiscard]] bool AwaitingConfirmation() const noexcept { return State == Phase::kQueued; }
    [[nodiscard]] std::span<const AssetEditResult> Results() const noexcept { return Completed; }

private:
    std::optional<AssetDrag> Drag;
    std::uint64_t Token{};
    enum class Phase : std::uint8_t
    {
        kIdle,
        kQueued,
        kRunning,
        kReview,
    };
    struct Observed
    {
        std::vector<asset_tools::FileRecord> Files;
    };
    void Enqueue(std::span<const AssetEdit> entries, const EditorAssetIndex* index);
    Phase State{};
    std::vector<AssetEdit> Entries;
    std::vector<Observed> Sources;
    asset_tools::AssetId Project{};
    std::vector<AssetEditResult> Completed;
    std::size_t Next{};
    std::vector<AssetPathUse> Paths;
    std::uint64_t ReviewEpoch{};
    std::uint64_t ReviewRevision{};
};
} // namespace pg::editor
