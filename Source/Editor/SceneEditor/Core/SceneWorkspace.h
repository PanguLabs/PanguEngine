#pragma once

#include "AssetEdits.h"
#include "AuthorReferences.h"
#include "SceneSourceFile.h"
#include <AssetScan.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pg::editor
{
class ScenePlaySession;
enum class CollisionChoice : std::uint8_t
{
    kReport,
    kKeepTarget,
    kUseIncoming,
};

enum class EditErrorReason : std::uint8_t
{
    kContent,
    kNotOpen,
    kAlreadyOpen,
    kDirtyDocument,
    kInvalidOperation,
    kOverrideCollision,
    kReadFailed,
    kSaveFailed,
    kNothingToUndo,
    kVersionChanged,
    kNothingToRedo,
    kDragExpired,
    kAssetChanged,
    kAssetKindMismatch,
    kAssetDomain,
    kAssetField,
    kReadOnly,
};

struct OverrideCollision
{
    scene::OverrideRecord Incoming;
    scene::OverrideRecord Target;
};

struct EditError
{
    EditErrorReason Reason{};
    scene::AssetId Document;
    std::optional<scene::ContentIssue> Content;
    std::optional<OverrideCollision> Collision;
};

using Status = std::expected<void, EditError>;

// 编辑键相对于作者文档。路径的首项是持久记录的 TopPlacement，其余项属于记录的 Key。
struct SetField
{
    scene::FieldKey Key;
    scene::FieldValue Value;
};

struct RestoreInheritance
{
    scene::FieldKey Key;
};

struct DeleteNode
{
    scene::NodeId Node;
};

struct RestoreNode
{
    scene::DocumentNode Node;
};

struct DeletePlacement
{
    scene::PlacementId Placement;
};

struct RestorePlacement
{
    scene::DocumentPlacement Placement;
};

struct DiscardOverride
{
    scene::FieldKey Key;
};

struct OverrideRebind
{
    scene::FieldKey From;
    scene::FieldKey To;
    CollisionChoice Choice{};
};

struct RewriteReference
{
    scene::FieldKey Key;
    scene::ReferenceValue Value;
};

struct EditOperation
{
    scene::AssetId Document;
    std::variant<SetField, RestoreInheritance, DeleteNode, RestoreNode, DeletePlacement, RestorePlacement,
                 DiscardOverride, OverrideRebind, RewriteReference>
        Change;
};

struct EditTransaction
{
    // 重绑助手写入此文档。跨文档的命令逐项指定写入文档。
    scene::AssetId Document;
    std::vector<EditOperation> Operations;
};

[[nodiscard]] Status RebindOverride(EditTransaction& edit, const scene::FieldKey& from, const scene::FieldKey& to,
                                    CollisionChoice choice);

// 由编辑器线程使用。Open 和 Read 首次载入文档，Save 将当前快照写入磁盘。
class SceneWorkspace final : public scene::ContentSource
{
public:
    explicit SceneWorkspace(scene::FieldSchema schema);
    ~SceneWorkspace() override = default;
    SceneWorkspace(const SceneWorkspace&) = delete;
    SceneWorkspace& operator=(const SceneWorkspace&) = delete;
    SceneWorkspace(SceneWorkspace&&) = delete;
    SceneWorkspace& operator=(SceneWorkspace&&) = delete;

    // 直接调用者负责授权实体路径。会话从宿主白名单和 Registry 记录独立绑定每个来源。
    [[nodiscard]] Status Register(scene::AssetId id, const std::filesystem::path& path,
                                  std::optional<scene::DocumentKind> kind = std::nullopt);
    [[nodiscard]] std::uint64_t Revision() const noexcept { return EditRevision; }
    // 由宿主绑定已确认的实体 Project/Assets。仅显式授权后允许移出到另一个未挂载目录。
    [[nodiscard]] pg::Status BindAssetEditHost(const std::filesystem::path& projectRoot,
                                               const std::filesystem::path& moveOutRoot = {},
                                               std::vector<AssetPathUse> paths = {});
    [[nodiscard]] Status Open(scene::AssetId id, const std::filesystem::path& path);
    [[nodiscard]] Status Close(scene::AssetId id);
    [[nodiscard]] Status Save(scene::AssetId id);
    [[nodiscard]] Status Apply(const EditTransaction& edit);
    [[nodiscard]] Status Undo();
    [[nodiscard]] Status Redo();
    [[nodiscard]] bool CanUndo() const noexcept { return AppliedChanges != 0; }
    [[nodiscard]] bool CanRedo() const noexcept { return AppliedChanges < History.size(); }
    [[nodiscard]] bool IsDirty(scene::AssetId id) const;
    [[nodiscard]] std::expected<scene::SceneDocument, scene::ContentIssue> Read(scene::AssetId asset) override;
    // 借用的索引须晚于工作区销毁，刷新后使用同一索引的新快照。
    void BindAuthorIndex(const EditorAssetIndex& index) noexcept { AuthorIndex = &index; }
    [[nodiscard]] scene::Composition Preview(scene::AssetId root);

private:
    friend scene::Composition ComposeAuthorScene(SceneWorkspace& workspace, scene::AssetId root,
                                                 const EditorAssetIndex& index);
    friend class ScenePlaySession;
    friend class SceneDocumentSession;
    friend struct detail::AssetEditAccess;
    friend struct detail::AssetEditData;
    friend pg::Result<std::vector<AuthorUse>> FindAuthorUses(const EditorAssetIndex& index,
                                                             const SceneWorkspace& workspace, scene::AssetId id);
    class StagedSource;
    [[nodiscard]] scene::Composition ComposeFields(scene::AssetId root);
    using Snapshot = std::shared_ptr<const scene::SceneDocument>;

    struct Entry
    {
        std::filesystem::path Path;
        std::optional<scene::DocumentKind> Kind;
        Snapshot Current;
        Snapshot Saved;
        bool Writable{true};
        std::optional<detail::SceneVersion> Version = std::nullopt;
        std::optional<asset_tools::FileRecord> Origin = std::nullopt;
        std::uint64_t OriginEpoch{};
        [[nodiscard]] bool IsDirty() const { return Current != Saved && *Current != *Saved; }
    };

    struct DocumentChange
    {
        scene::AssetId Asset;
        std::filesystem::path Path;
        Snapshot Before;
        Snapshot After;
    };

    [[nodiscard]] static Status Load(scene::AssetId id, Entry& entry);
    [[nodiscard]] Status Replay(std::size_t index, bool forward);
    void RefreshPreviews();

    scene::FieldSchema Schema;
    const EditorAssetIndex* AuthorIndex{};
    scene::AssetId AuthorProjectId{};
    struct EditHost
    {
        std::filesystem::path Root;
        detail::SceneFileIdentity Identity;
        std::filesystem::path Out;
        detail::SceneFileIdentity OutIdentity{};
        std::vector<AssetPathUse> Paths;
    };
    std::shared_ptr<const EditHost> Host;
    std::map<scene::AssetId, Entry> Documents;
    std::vector<std::vector<DocumentChange>> History;
    std::size_t AppliedChanges{};
    std::uint64_t EditRevision{};
    std::vector<ScenePlaySession*> Previews;
};
} // namespace pg::editor
