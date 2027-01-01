#pragma once

#include "AssetDrop.h"
#include "EditorAssetIndex.h"
#include "SceneWorkspace.h"

#include <ModuleIdentity.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <variant>

namespace pg::engine
{
class EngineHost;
}

namespace pg::editor
{
class ScenePlaySession;

enum class DirtyChoice : std::uint8_t
{
    kAsk,
    kSave,
    kDiscard,
    kCancel,
};

enum class EditorOpenState : std::uint8_t
{
    kRetained,
    kOpened,
    kFocused,
    kNeedsDecision,
    kStopPlay,
    kRetiring,
};

struct EditorOpenResult
{
    EditorOpenState State{};
    std::optional<AssetIssue> AssetFailure{};
    std::optional<EditError> EditFailure{};
    std::optional<scene::SceneReport> PreviewFailure{};
};

using EditorSaveError = std::variant<AssetIssue, EditError>;

// 主线程在帧借用之外切换。projectRoot 是启动时确认的实体项目目录。
// 宿主和索引的寿命覆盖文档会话。
class SceneDocumentSession final
{
public:
    SceneDocumentSession(engine::EngineHost& host, const EditorAssetIndex& assets, std::filesystem::path projectRoot,
                         scene::FieldSchema schema, module::ModuleId project);
    ~SceneDocumentSession();
    SceneDocumentSession(const SceneDocumentSession&) = delete;
    SceneDocumentSession& operator=(const SceneDocumentSession&) = delete;
    SceneDocumentSession(SceneDocumentSession&&) = delete;
    SceneDocumentSession& operator=(SceneDocumentSession&&) = delete;

    [[nodiscard]] EditorOpenResult OpenScene(std::string_view key, DirtyChoice choice);
    [[nodiscard]] std::optional<AssetIssue> CurrentIdentityConflict() const;
    // 确认切换、关闭和保存都覆盖会话内的场景及 Prefab。
    [[nodiscard]] bool IsDirty() const;
    [[nodiscard]] std::expected<void, EditorSaveError> Save();
    // 返回当前作者文档的合成结果。持有的视图只在本次面板绘制期间使用。
    [[nodiscard]] const scene::Composition* AuthoringScene();
    [[nodiscard]] static std::optional<std::array<double, 3>> LocalPosition(const scene::NodeRecipe& node);
    [[nodiscard]] pg::editor::Status SetLocalPosition(const scene::ResolvedTarget& target,
                                                      std::array<double, 3> position);
    [[nodiscard]] std::optional<AssetDrag> BeginAssetDrag(std::string_view key);
    [[nodiscard]] Status DropAsset(const AssetDrag& drag, const scene::FieldKey& key);
    // 调用方在退休 World 前解除对应的 Renderer 绑定。
    [[nodiscard]] pg::Status RetirePrevious();
    [[nodiscard]] pg::Status Close();

    [[nodiscard]] scene::AssetId Root() const noexcept;
    [[nodiscard]] std::string_view Key() const noexcept;
    [[nodiscard]] SceneWorkspace* Workspace() noexcept;
    [[nodiscard]] ScenePlaySession* Play() noexcept;
    [[nodiscard]] const std::optional<scene::ObjectKey>& Selection() const noexcept;
    void Select(std::optional<scene::ObjectKey> selection);

private:
    struct Document;
    [[nodiscard]] bool VerifyAuthorDocument(scene::AssetId id, bool writing) const;
    engine::EngineHost& Host;
    const EditorAssetIndex& Assets;
    std::filesystem::path ProjectRoot;
    scene::FieldSchema Schema;
    module::ModuleId Project;
    std::uint64_t SessionNumber{};
    std::unique_ptr<Document> Current;
    std::unique_ptr<Document> Retiring;
    std::optional<scene::ObjectKey> SelectedObject;
};
} // namespace pg::editor
