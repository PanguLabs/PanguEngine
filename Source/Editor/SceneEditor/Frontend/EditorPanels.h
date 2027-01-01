#pragma once

#include "AssetBrowser.h"
#include "AssetInspector.h"
#include "EditorPlay.h"
#include <AuthorReferences.h>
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
    kAllowFallback,
    kStop,
};

class EditorPanels
{
public:
    unsigned Draw(const EditorAssetIndex& assets, SceneDocumentSession* documents = nullptr,
                  std::string_view previewDiagnostic = {}, EditorPlay::State play = EditorPlay::State::kEditing,
                  bool confirmClose = false, SceneWorkspace* emptyWorkspace = nullptr);
    [[nodiscard]] AssetBrowser& Browser() noexcept { return Batch; }
    void BindAssets(EditorAssetAccess* access) noexcept { RuntimeAssets = access; }
    [[nodiscard]] InspectorAction TakeInspectorAction();
    void ShowAuthorError(std::string diagnostic);
    [[nodiscard]] bool TakeRefreshRequest() noexcept;
    [[nodiscard]] std::optional<SceneOpenRequest> TakeOpenRequest();
    [[nodiscard]] std::optional<PlayAction> TakePlayAction();
    [[nodiscard]] std::optional<DirtyChoice> TakeCloseChoice();
    void ShowRefreshResult();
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
        AssetSelection PreviousAsset;
        std::optional<scene::ObjectKey> PreviousObject;
    };

    void DrawToolbar(SceneDocumentSession* documents, EditorPlay::State play, bool confirmClose);
    void RebuildHierarchy(const EditorAssetIndex& assets, SceneDocumentSession& documents);
    void DrawHierarchy(const scene::ObjectKey& parent, SceneDocumentSession& documents);
    void DrawInspector(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly,
                       SceneWorkspace* emptyWorkspace);
    void DrawPosition(SceneDocumentSession& documents, const scene::ResolvedTarget& target,
                      std::array<double, 3> position, bool readOnly);
    void DrawResourceFields(SceneDocumentSession& documents, const scene::NodeRecipe& node, bool readOnly);
    void DrawAssets(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly);
    void DrawEntry(const AssetEntry& entry, const std::string& label, SceneDocumentSession* documents);
    void DrawAuthorRows(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly);
    void DrawAssetMenu(const EditorAssetIndex& assets, const AssetRow& row);
    void DrawBatch(const EditorAssetIndex& assets, bool readOnly);
    void DrawImportDecision(const EditorAssetIndex& assets, const std::string& key, bool missing);
    void DrawSource(const EditorAssetIndex& assets, const AssetEntry& entry, const SceneWorkspace* workspace);
    void DrawOpenDecision();
    void DrawCloseDecision(bool confirmClose, SceneDocumentSession* documents);

    std::map<scene::ObjectKey, HierarchyRow> Rows;
    std::multimap<scene::ObjectKey, scene::ObjectKey> Children;
    scene::AssetId HierarchyRoot;
    std::optional<std::uint64_t> HierarchyRevision;
    std::array<std::array<char, 64>, 3> PositionDraft{};
    std::optional<std::size_t> ActiveAxis;
    std::array<char, 256> Query{};
    AssetBrowser Batch;
    EditorAssetAccess* RuntimeAssets{};
    InspectorAction Inspection;
    std::array<char, 64> IdFilter{};
    std::array<char, 128> TagFilter{};
    int KindFilter{};
    int StatusFilter{};
    int DomainFilter{};
    std::array<char, 512> Target{};
    std::array<char, 1024> External{};
    std::array<char, 64> PairId{};
    std::uint64_t RowEpoch{};
    std::uint64_t MenuEpoch{};
    std::string MenuKey;
    AssetQuery Filter;
    std::vector<AssetRow> AuthorRows;
    std::vector<AuthorUse> References;
    std::string ReferenceKey;
    std::uint64_t ReferenceEpoch{};
    std::uint64_t ReferenceRevision{};
    bool ReferencesKnown{};
    AssetSelection SelectedAsset;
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
