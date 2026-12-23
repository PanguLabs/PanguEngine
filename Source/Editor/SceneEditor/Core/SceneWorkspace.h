#pragma once

#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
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

    [[nodiscard]] Status Register(scene::AssetId id, const std::filesystem::path& path,
                                  std::optional<scene::DocumentKind> kind = std::nullopt);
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
    [[nodiscard]] scene::Composition Preview(scene::AssetId root);

private:
    friend class ScenePlaySession;
    using Snapshot = std::shared_ptr<const scene::SceneDocument>;

    struct Entry
    {
        std::filesystem::path Path;
        std::optional<scene::DocumentKind> Kind;
        Snapshot Current;
        Snapshot Saved;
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
    std::map<scene::AssetId, Entry> Documents;
    std::vector<std::vector<DocumentChange>> History;
    std::size_t AppliedChanges{};
    std::vector<ScenePlaySession*> Previews;
};
} // namespace pg::editor
