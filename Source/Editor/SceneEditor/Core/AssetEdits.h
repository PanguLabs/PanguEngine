#pragma once
#include <AssetIdentity.h>
#include <Error.h>
#include <Result.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::editor
{
class EditorAssetIndex;
class SceneWorkspace;

// 保留编辑错误域中已有的 3、4、5 三个值。调用方可逐项解释失败，仍通过 pg::Result 传播。
enum class AssetEditFailure : std::uint8_t
{
    kInvalidRequest = 3,
    kInputsChanged,
    kRecovery,
    kTargetOccupied,
    kTargetPath,
    kIdentityMismatch,
    kDuplicateIdentity,
    kMetadata,
    kMetadataPresent,
    kKnownSource,
    kReferences,
    kWorkspace,
    kSource,
    kDirty,
    kStaging,
    kPublish,
    kRefresh,
    kTexture,
    kPaths,
};
[[nodiscard]] constexpr pg::Error MakeAssetEditError(AssetEditFailure failure)
{
    return {ErrorDomainId::Constant<0x70672e6173696478ULL>(), std::to_underlying(failure)};
}
namespace detail
{
struct AssetEditData;
struct AssetEditAccess;
} // namespace detail

enum class AssetEditOperation : std::uint8_t
{
    kImport,
    kMove,
    kCopy,
    kDelete,
    kMoveOut,
    kRepairCopy,
    kCreateMaterial,
};
enum class AssetIdentityDecision : std::uint8_t
{
    kUnknown,
    kNew,
    kRestore,
    kPair,
};

struct AssetEdit
{
    AssetEditOperation Operation{};
    AssetIdentityDecision Decision{};
    std::string Source;
    std::string Target;
    // 导入根外源、提供恢复用的 .meta 或指定已授权的移出目标。
    std::filesystem::path External{};
    asset_tools::AssetId Expected{};
};

struct AssetPathUse
{
    std::string Key;
    std::string Location;
    bool Resolved{true};
    bool operator==(const AssetPathUse&) const = default;
};

class AssetEditPlan
{
public:
    [[nodiscard]] asset_tools::AssetId Id() const;
    [[nodiscard]] std::string_view Key() const;
    [[nodiscard]] std::size_t WriteCount() const;
    [[nodiscard]] std::span<const AssetPathUse> PathUses() const;
    [[nodiscard]] bool ConfirmPaths(std::span<const AssetPathUse> reviewed);

private:
    friend struct detail::AssetEditAccess;
    explicit AssetEditPlan(std::shared_ptr<const detail::AssetEditData> data);
    std::shared_ptr<const detail::AssetEditData> Data;
    bool Reviewed{};
};

// 编辑线程串行使用，计划绑定本轮磁盘快照、工作区、宿主授权及文档修订。
[[nodiscard]] pg::Result<AssetEditPlan> PlanAssetEdit(const EditorAssetIndex& index, const SceneWorkspace& workspace,
                                                      const AssetEdit& edit);
[[nodiscard]] pg::Result<AssetEditPlan> PlanBaseColorMaterial(const EditorAssetIndex& index,
                                                              const SceneWorkspace& workspace,
                                                              asset_tools::ProductId texture,
                                                              std::string_view targetKey);
[[nodiscard]] pg::Status ApplyAssetEdit(EditorAssetIndex& index, SceneWorkspace& workspace, const AssetEditPlan& plan);
} // namespace pg::editor
