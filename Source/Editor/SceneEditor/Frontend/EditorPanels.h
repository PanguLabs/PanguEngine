#pragma once

#include "EditorPlay.h"
#include <EditorAssetIndex.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pg::editor
{
void ConfigureEditorDocking();

struct SceneOpenRequest
{
    std::string Key;
    DirtyChoice Choice{};
};

enum class PlayAction : std::uint8_t
{
    kStart,
    kStop,
};

class EditorPanels
{
public:
    unsigned Draw(const EditorAssetIndex& assets, SceneDocumentSession* documents = nullptr,
                  std::string_view previewDiagnostic = {}, EditorPlay::State play = EditorPlay::State::kEditing,
                  bool confirmClose = false);
    [[nodiscard]] bool TakeRefreshRequest() noexcept;
    [[nodiscard]] std::optional<SceneOpenRequest> TakeOpenRequest();
    [[nodiscard]] std::optional<PlayAction> TakePlayAction();
    [[nodiscard]] std::optional<DirtyChoice> TakeCloseChoice();
    void ShowRefreshResult(const std::expected<void, AssetIssue>& result);
    void ShowOpenResult(std::string_view key, const EditorOpenResult& result);
    void ShowSaveResult(std::string_view key, const std::expected<void, EditorSaveError>& result);
    void ShowPlayDiagnostic(std::string diagnostic);
    void ShowPlayConflict(const AssetIssue& issue);

private:
    struct HierarchyRow
    {
        std::string Name;
        std::optional<scene::ResolvedTarget> Target;
    };

    struct AssetClick
    {
        std::string Key;
        std::string PreviousAsset;
        std::optional<scene::ObjectKey> PreviousObject;
    };

    void DrawToolbar(SceneDocumentSession* documents, EditorPlay::State play, bool confirmClose);
    void RebuildHierarchy(const EditorAssetIndex& assets, SceneDocumentSession& documents);
    void DrawHierarchy(const scene::ObjectKey& parent, SceneDocumentSession& documents);
    void DrawInspector(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly);
    void DrawPosition(SceneDocumentSession& documents, const scene::ResolvedTarget& target,
                      std::array<double, 3> position, bool readOnly);
    void DrawAssets(const EditorAssetIndex& assets, SceneDocumentSession* documents);
    void DrawOpenDecision();
    void DrawCloseDecision(bool confirmClose, SceneDocumentSession* documents);

    std::map<scene::ObjectKey, HierarchyRow> Rows;
    std::multimap<scene::ObjectKey, scene::ObjectKey> Children;
    scene::AssetId HierarchyRoot;
    std::optional<std::uint64_t> HierarchyRevision;
    std::array<std::array<char, 64>, 3> PositionDraft{};
    std::optional<std::size_t> ActiveAxis;
    std::array<char, 256> Query{};
    std::string CachedQuery;
    std::vector<AssetEntry> SearchResults;
    std::string Directory;
    std::string SelectedAsset;
    std::optional<AssetClick> FirstAssetClick;
    std::string OpenDiagnostic;
    std::string RefreshDiagnostic;
    std::string EditDiagnostic;
    std::string PlayDiagnostic;
    std::optional<SceneOpenRequest> OpenRequest;
    std::optional<std::string> PendingDecision;
    std::optional<PlayAction> PlayRequest;
    std::optional<DirtyChoice> CloseChoice;
    bool OpenDecision{};
    bool FocusScene{};
    bool RefreshRequested{};
};
} // namespace pg::editor
