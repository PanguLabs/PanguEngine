#ifdef PG_EDITOR_ASSET_OBSERVATION
#include <EditorAssetObservation.h>
#else
namespace pg::editor::observation
{
inline void Item(const auto&) {}
} // namespace pg::editor::observation

#endif
#include "AssetBrowser.h"
#include "AssetInspector.h"
#include "EditorInput.h"
#include "EditorPanels.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include <AssetAnalysisTypes.h>
#include <AssetEdits.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <AuthorReferences.h>
#include <AuthorScene.h>
#include <EditorAssetIndex.h>
#include <PanguPlatform.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#if PG_PLATFORM_MACOS
#include <ios>
#include <locale>
#include <sstream>
#else
#include <charconv>
#include <system_error>
#endif
#include <optional>
#include <print>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
constexpr const char* kHierarchy = "Hierarchy";
constexpr const char* kInspector = "Inspector";
constexpr const char* kAssets = "Assets";
constexpr const char* kScene = "###EditorSceneView";
constexpr const char* kDirtyDecision = "Unsaved changes";
// 中央区域由场景独占，仅空节点支持透明和输入穿透。
constexpr ImGuiDockNodeFlags kDockFlags =
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode;

void BuildInitialLayout(ImGuiID id, const ImGuiViewport& viewport)
{
    // Dear ImGui 使用有符号位掩码标识停靠节点。
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace | kDockFlags);
    ImGui::DockBuilderSetNodeSize(id, viewport.WorkSize);
    ImGuiID center = id;
    const auto assets = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28F, nullptr, &center);
    const auto hierarchy = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.21F, nullptr, &center);
    const auto inspector = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.28F, nullptr, &center);
    ImGui::DockBuilderDockWindow(kHierarchy, hierarchy);
    ImGui::DockBuilderDockWindow(kInspector, inspector);
    ImGui::DockBuilderDockWindow(kAssets, assets);
    ImGui::DockBuilderFinish(id);
}

void RestoreSceneArea(ImGuiID dockspace, const ImGuiViewport& viewport)
{
    if (ImGui::DockBuilderGetNode(dockspace) == nullptr)
    {
        BuildInitialLayout(dockspace, viewport);
        return;
    }
    // 首帧根节点的 CentralNode 尚未汇总，直接检查旧 INI 中各面板绑定的叶节点。
    constexpr std::array kPanels{kHierarchy, kInspector, kAssets};
    std::vector<const char*> displaced;
    ImGuiID destination{};
    for (const auto* name : kPanels)
    {
        const auto* settings = ImGui::FindWindowSettingsByID(ImHashStr(name));
        const auto* node = settings != nullptr ? ImGui::DockBuilderGetNode(settings->DockId) : nullptr;
        if (node == nullptr || !node->IsLeafNode())
        {
            continue;
        }
        if (node->IsCentralNode())
        {
            displaced.push_back(name);
        }
        else if (destination == 0)
        {
            destination = node->ID;
        }
    }
    if (!displaced.empty() && destination == 0)
    {
        BuildInitialLayout(dockspace, viewport);
        return;
    }
    for (const auto* name : displaced)
    {
        ImGui::DockBuilderDockWindow(name, destination);
    }
}

void DrawMutedText(const char* text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

[[nodiscard]] const char* AssetKindName(AssetKind kind)
{
    switch (kind)
    {
    case AssetKind::kScene:
        return "Scene";
    case AssetKind::kPrefab:
        return "Prefab";
    case AssetKind::kMesh:
        return "Mesh";
    case AssetKind::kTexture:
        return "Texture";
    case AssetKind::kInputMapping:
        return "Input Mapping";
    case AssetKind::kMaterial:
        return "Material";
    case AssetKind::kImportPreset:
        return "Import Preset";
    case AssetKind::kUnknown:
        return "Unknown";
    }
    return "";
}

[[nodiscard]] const char* AssetIssueName(AssetIssueReason reason)
{
    switch (reason)
    {
    case AssetIssueReason::kInvalidPath:
        return "Invalid path";
    case AssetIssueReason::kOutsideRoot:
        return "Outside Assets";
    case AssetIssueReason::kMissing:
        return "Missing";
    case AssetIssueReason::kUnreadable:
        return "Unreadable";
    case AssetIssueReason::kInvalidDocument:
        return "Invalid document";
    case AssetIssueReason::kDuplicateIdentity:
        return "Duplicate asset ID";
    case AssetIssueReason::kNotScene:
        return "Not a scene";
    }
    return "";
}

// ImGui 将 ### 解释为 ID 分隔符，资源键用可逆编码入栈，文本按原样绘制。
[[nodiscard]] bool SelectAssetRow(std::string_view key, const std::string& label, bool selected,
                                  bool doubleClick = true)
{
    std::string id;
    for (const char character : key)
    {
        if (character == '#' || character == '%')
        {
            id += character == '#' ? "%23" : "%25";
        }
        else
        {
            id += character;
        }
    }
    ImGui::PushID(id.c_str());
    const auto flags = doubleClick ? ImGuiSelectableFlags_AllowDoubleClick : ImGuiSelectableFlags_None;
    const bool pressed = ImGui::Selectable("##Row", selected, flags, {0.0F, ImGui::GetTextLineHeight()});
    auto position = ImGui::GetItemRectMin();
    position.y += ImGui::GetStyle().ItemSpacing.y * 0.5F;
    ImGui::GetWindowDrawList()->AddText(position, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
    ImGui::PopID();
    return pressed;
}

[[nodiscard]] std::string DescribeAssetIssue(const AssetIssue& issue)
{
    std::string result = AssetIssueName(issue.Reason);
    if (issue.Native)
    {
        result += std::format(" (native {:x}/{})", issue.Native->Source.Value, issue.Native->Value);
    }
    if (issue.Id.IsValid())
    {
        result += std::format(" {:016x}{:016x}", issue.Id.High, issue.Id.Low);
    }
    for (const auto& path : issue.Paths)
    {
        result += '\n';
        result += path;
    }
    return result;
}

[[nodiscard]] std::string DescribeEditFailure(const EditError& failure, std::string_view key)
{
    switch (failure.Reason)
    {
    case EditErrorReason::kDragExpired:
        return "The asset index, scene or selection changed. Drag again.";
    case EditErrorReason::kAssetChanged:
        return "The asset identity, product or source changed. Refresh and drag again.";
    case EditErrorReason::kAssetKindMismatch:
        return "The asset kind does not match this field.";
    case EditErrorReason::kAssetDomain:
        return "The project domain or delivery policy does not allow this reference.";
    case EditErrorReason::kAssetField:
        return "The selected node no longer has this resource field.";
    case EditErrorReason::kReadOnly:
        return "The current scene is read-only.";
    default:
        break;
    }
    if (failure.Content)
    {
        return scene::FormatContentIssue(*failure.Content, key);
    }
    if (failure.Reason == EditErrorReason::kSaveFailed)
    {
        return "Could not save the current scene.";
    }
    if (failure.Reason == EditErrorReason::kVersionChanged)
    {
        return "The scene source or project inputs changed.";
    }
    return std::format("Scene operation failed for {} (error {})", key, static_cast<unsigned>(failure.Reason));
}

[[nodiscard]] scene::ObjectKey InRoot(const std::vector<scene::PlacementId>& instance, const scene::ObjectKey& object)
{
    scene::ObjectKey key{.Placements = instance, .Node = object.Node};
    key.Placements.append_range(object.Placements);
    return key;
}

[[nodiscard]] std::string RowId(scene::AssetId root, const scene::ObjectKey& key)
{
    auto id = std::format("{:016x}{:016x}", root.High, root.Low);
    for (const auto placement : key.Placements)
    {
        id += std::format("/{:016x}{:016x}", placement.High, placement.Low);
    }
    return id + std::format("#{:016x}{:016x}", key.Node.High, key.Node.Low);
}

[[nodiscard]] std::optional<double> ParsePosition(std::string_view text)
{
    if (text.starts_with('+'))
    {
        text.remove_prefix(1);
        if (text.starts_with('-') || text.starts_with('+'))
        {
            return std::nullopt;
        }
    }
    double value{};
#if PG_PLATFORM_MACOS
    // 当前 macOS 部署目标尚未提供浮点 std::from_chars，固定 C locale 并拒绝空白。
    std::istringstream field(std::string{text});
    field.imbue(std::locale::classic());
    if (!(field >> std::noskipws >> value) || !field.eof() || !std::isfinite(value))
#else
    const auto* begin = text.data();
    // 输入缓冲区的尾指针用于检查整个字段是否都是有效数字。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
    const auto* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value))
#endif
    {
        return std::nullopt;
    }
    return value;
}

void DrawDiagnostic(std::string_view diagnostic)
{
    if (!diagnostic.empty())
    {
        ImGui::PushTextWrapPos();
        // Dear ImGui 的未格式化文本接口使用半开指针区间。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
        ImGui::TextUnformatted(diagnostic.data(), diagnostic.data() + diagnostic.size());
        ImGui::PopTextWrapPos();
    }
}
} // namespace

void ConfigureEditorDocking()
{
    auto& io = ImGui::GetIO();
    // Dear ImGui 定义 ConfigFlags 为有符号位掩码。
    // NOLINTBEGIN(bugprone-signed-bitwise)
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
    // NOLINTEND(bugprone-signed-bitwise)
}

unsigned EditorPanels::Draw(const EditorAssetIndex& assets, SceneDocumentSession* documents,
                            std::string_view previewDiagnostic, EditorPlay::State play, bool confirmClose,
                            SceneWorkspace* emptyWorkspace)
{
    const bool readOnly = play != EditorPlay::State::kEditing || confirmClose;
    const bool hadSelection = !SelectedAsset.Key.empty();
    SelectedAsset.Refresh(assets);
    if (hadSelection && SelectedAsset.Key.empty())
    {
        FirstAssetClick.reset();
        if (documents != nullptr)
        {
            documents->Select(std::nullopt);
        }
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        FirstAssetClick.reset();
    }
    // 同一帧可能先失焦再回焦，已消费的事件仍保留这一过程。
    const auto lostFocus = [](const ImGuiInputEvent& event)
    {
        // Dear ImGui 用事件类型标记联合体的活动成员。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
        return event.Type == ImGuiInputEventType_Focus && !event.AppFocused.Focused;
    };
    if (ActiveAxis && (readOnly || std::ranges::any_of(ImGui::GetCurrentContext()->InputEventsTrail, lostFocus)))
    {
        ImGui::ClearActiveID();
        ActiveAxis.reset();
    }
    DrawToolbar(documents, play, confirmClose);
    const auto* viewport = ImGui::GetMainViewport();
    // 使用带稳定 ID 的主视口 DockSpace，INI 恢复后直接复用已有布局。
    const auto dockspace = ImGui::GetID("PanguSceneEditorDockspace");
    if (ImGui::FindWindowByName(kHierarchy) == nullptr || ImGui::DockBuilderGetNode(dockspace) == nullptr)
    {
        RestoreSceneArea(dockspace, *viewport);
    }
    ImGui::DockSpaceOverViewport(dockspace, viewport, kDockFlags);

    if (ImGui::Begin(kHierarchy))
    {
        if (documents == nullptr || !documents->Root().IsValid())
        {
            DrawMutedText("No scene open");
        }
        else
        {
            RebuildHierarchy(assets, *documents);
            DrawHierarchy({}, *documents);
        }
    }
    ImGui::End();

    if (ImGui::Begin(kAssets))
    {
        DrawAssets(assets, documents, readOnly);
    }
    ImGui::End();

    if (ImGui::Begin(kInspector))
    {
        DrawInspector(assets, documents, readOnly, emptyWorkspace);
    }
    else
    {
        ActiveAxis.reset();
    }
    ImGui::End();

    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && Batch.DragToken() != 0)
    {
        const auto* payload = ImGui::GetDragDropPayload();
        if (payload != nullptr && payload->IsDataType(kAssetPayload))
        {
            EditDiagnostic = "Drop on a resource field of the selected scene node.";
            ImGui::SetWindowFocus(kAssets);
        }
        Batch.ArmDrag(std::nullopt);
    }
    if (const auto* central = ImGui::DockBuilderGetCentralNode(dockspace); central != nullptr)
    {
        ImGui::SetNextWindowPos(central->Pos);
        ImGui::SetNextWindowSize(central->Size);
        if (std::exchange(FocusScene, false))
        {
            ImGui::SetNextWindowFocus();
        }
        // 场景绘制仍由 Renderer 完成，透明窗口仅承载诊断和编辑焦点。
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        constexpr auto kSceneFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin(kScene, nullptr, kSceneFlags))
        {
            DrawDiagnostic(OpenDiagnostic);
            DrawDiagnostic(EditDiagnostic);
            DrawDiagnostic(PlayDiagnostic);
            DrawDiagnostic(previewDiagnostic);
        }
        ImGui::End();
    }
    DrawOpenDecision();
    DrawCloseDecision(confirmClose, documents);
    EditorPlatform::DrawPreedit();
    return dockspace;
}

void EditorPanels::DrawToolbar(SceneDocumentSession* documents, EditorPlay::State play, bool confirmClose)
{
    if (!ImGui::BeginMainMenuBar())
    {
        return;
    }
    auto* workspace = documents != nullptr ? documents->Workspace() : nullptr;
    const bool dirty = documents != nullptr && documents->IsDirty();
    const bool editing = play == EditorPlay::State::kEditing;
    const bool canSave = dirty && editing && !confirmClose && !EditorPlatform::HasPreedit();
    // ImGui 在下一帧应用快捷键路由，文档干净时也要注册。
    const bool saveShortcut = SaveShortcut();
    ImGui::BeginDisabled(!canSave);
    const bool saveButton = ImGui::Button("Save");
    observation::Item("Save");
    ImGui::EndDisabled();
    if (canSave && (saveShortcut || saveButton))
    {
        ShowSaveResult(documents->Key(), documents->Save());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(workspace == nullptr || !workspace->CanUndo() || !editing || confirmClose);
    if (ImGui::Button("Undo") && workspace != nullptr && documents != nullptr)
    {
        EditDiagnostic.clear();
        if (const auto undone = workspace->Undo(); !undone)
        {
            EditDiagnostic = DescribeEditFailure(undone.error(), documents->Key());
        }
    }
    observation::Item("Undo");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(workspace == nullptr || !workspace->CanRedo() || !editing || confirmClose);
    if (ImGui::Button("Redo") && workspace != nullptr && documents != nullptr)
    {
        EditDiagnostic.clear();
        if (const auto redone = workspace->Redo(); !redone)
        {
            EditDiagnostic = DescribeEditFailure(redone.error(), documents->Key());
        }
    }
    observation::Item("Redo");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (play == EditorPlay::State::kStopping)
    {
        DrawMutedText("Stopping...");
    }
    else
    {
        ImGui::BeginDisabled(workspace == nullptr || confirmClose);
        if (ImGui::Button(editing ? "Play" : "Stop"))
        {
            PlayRequest = editing ? PlayAction::kStart : PlayAction::kStop;
        }
        observation::Item(editing ? "Play" : "Stop");
        if (editing && documents != nullptr && documents->Play() != nullptr &&
            documents->Play()->AuthorIndex() != nullptr)
        {
            ImGui::SameLine();
            if (ImGui::Button("Play with optional textures missing"))
            {
                PlayRequest = PlayAction::kAllowFallback;
            }
        }
        ImGui::EndDisabled();
    }
    if (workspace != nullptr)
    {
        ImGui::SameLine();
        const auto title = std::format("{}{}", documents->Key(), documents->IsDirty() ? " *" : "");
        ImGui::TextUnformatted(title.c_str());
    }
    ImGui::EndMainMenuBar();
}

void EditorPanels::RebuildHierarchy(const EditorAssetIndex& assets, SceneDocumentSession& documents)
{
    const auto root = documents.Root();
    const auto revision = documents.Play()->PreviewRevision();
    if (HierarchyRoot == root && HierarchyRevision == revision)
    {
        return;
    }
    HierarchyRoot = root;
    HierarchyRevision = revision;
    Rows.clear();
    Children.clear();
    for (const auto& instance : documents.AuthoringScene()->Recipe.Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            const auto key = InRoot(instance.Placement, node.Key);
            const scene::ObjectKey placement{.Placements = key.Placements, .Node = {}};
            const auto parent = node.Parent ? InRoot(instance.Placement, *node.Parent) : placement;
            Children.emplace(parent.Placements == key.Placements ? parent : placement, key);
            Rows.emplace(
                key, HierarchyRow{.Name = node.Name,
                                  .Target = scene::ResolvedTarget{.Instance = instance.Placement, .Object = node.Key}});
        }
    }

    // 放置在作者文档中独立于节点存在，空 Prefab 和无法展开的依赖也显示放置行。
    struct PlacementFrame
    {
        scene::SceneDocument Document;
        std::vector<scene::PlacementId> Path;
        std::size_t NextPlacement{};
    };
    auto& workspace = *documents.Workspace();
    auto rootDocument = workspace.Read(root);
    if (rootDocument)
    {
        std::set active{root};
        std::vector stack{PlacementFrame{.Document = std::move(*rootDocument), .Path = {}}};
        while (!stack.empty())
        {
            auto& frame = stack.back();
            if (frame.NextPlacement == frame.Document.Placements.size())
            {
                active.erase(frame.Document.Asset);
                stack.pop_back();
                continue;
            }
            const auto& placement = frame.Document.Placements.at(frame.NextPlacement++);
            scene::ObjectKey key{.Placements = frame.Path, .Node = {}};
            key.Placements.push_back(placement.Id);
            const auto entries = assets.Entries();
            const auto entry = std::ranges::find(entries, placement.Asset, &AssetEntry::Id);
            const bool prefab = placement.Kind == scene::PlacementKind::kPrefab;
            const auto* label = prefab ? "Prefab" : "Scene";
            const auto name = entry == entries.end() ? std::string{label} : std::format("{}: {}", label, entry->Key);
            if (!Rows.try_emplace(key, HierarchyRow{.Name = name, .Target = {}}).second)
            {
                continue;
            }
            const scene::ObjectKey anchor{.Placements = frame.Path, .Node = placement.Parent.value_or(scene::NodeId{})};
            Children.emplace(Rows.contains(anchor) ? anchor : scene::ObjectKey{.Placements = frame.Path, .Node = {}},
                             key);
            if (!active.contains(placement.Asset))
            {
                auto child = workspace.Read(placement.Asset);
                if (child && child->Kind == (prefab ? scene::DocumentKind::kPrefab : scene::DocumentKind::kScene))
                {
                    active.insert(placement.Asset);
                    stack.push_back({.Document = std::move(*child), .Path = std::move(key.Placements)});
                }
            }
        }
    }
    if (documents.Selection() && !Rows.contains(*documents.Selection()))
    {
        documents.Select(std::nullopt);
        ActiveAxis.reset();
    }
}

void EditorPanels::DrawHierarchy(const scene::ObjectKey& parent, SceneDocumentSession& documents)
{
    std::vector stack{Children.equal_range(parent)};
    while (!stack.empty())
    {
        auto& range = stack.back();
        if (range.first == range.second)
        {
            stack.pop_back();
            if (!stack.empty())
            {
                ImGui::TreePop();
            }
            continue;
        }
        const auto& key = (range.first++)->second;
        const auto& row = Rows.at(key);
        const bool leaf = !Children.contains(key);
        // Dear ImGui 的树选项使用有符号位掩码。
        // NOLINTBEGIN(bugprone-signed-bitwise)
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow |
                                   ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_DefaultOpen;
        if (leaf)
        {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }
        if (row.Target && documents.Selection() == key && SelectedAsset.Key.empty())
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }
        // NOLINTEND(bugprone-signed-bitwise)
        // Dear ImGui 的带独立 ID 树节点以 C 格式串接收显示名。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
        const bool expanded = ImGui::TreeNodeEx(RowId(documents.Root(), key).c_str(), flags, "%s", row.Name.c_str());
#ifdef PG_EDITOR_ASSET_OBSERVATION
        observation::Item(RowId(documents.Root(), key));
#endif
        if (row.Target && ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
        {
            if (documents.Selection() != key || !SelectedAsset.Key.empty())
            {
                ActiveAxis.reset();
                EditDiagnostic.clear();
            }
            SelectedAsset = {};
            documents.Select(key);
        }
        if (expanded && !leaf)
        {
            stack.push_back(Children.equal_range(key));
        }
    }
}

void EditorPanels::DrawInspector(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly,
                                 SceneWorkspace* emptyWorkspace)
{
    if (const auto* selectedAsset = assets.FindEntry(SelectedAsset.Key))
    {
        ActiveAxis.reset();
        ImGui::TextUnformatted(AssetKindName(selectedAsset->Kind));
        DrawDiagnostic(selectedAsset->Key);
        if (assets.Author() != nullptr)
        {
            const auto* workspace = documents != nullptr ? documents->Workspace() : nullptr;
            DrawSource(assets, *selectedAsset, workspace != nullptr ? workspace : emptyWorkspace);
        }
        return;
    }
    if (documents != nullptr && documents->Root().IsValid())
    {
        RebuildHierarchy(assets, *documents);
        const auto& selection = documents->Selection();
        const auto row = selection ? Rows.find(*selection) : Rows.end();
        const auto target = row != Rows.end() ? row->second.Target : std::nullopt;
        if (selection && target)
        {
            const auto& instances = documents->AuthoringScene()->Recipe.Instances;
            const auto instance = std::ranges::find(instances, target->Instance, &scene::InstanceRecipe::Placement);
            if (instance != instances.end())
            {
                const auto node = std::ranges::find(instance->Nodes, target->Object, &scene::NodeRecipe::Key);
                if (node != instance->Nodes.end())
                {
                    DrawDiagnostic(node->Name);
                    if (assets.Author() != nullptr)
                    {
                        DrawResourceFields(*documents, *node, readOnly);
                    }
                    if (const auto position = SceneDocumentSession::LocalPosition(*node))
                    {
                        ImGui::PushID(RowId(documents->Root(), *selection).c_str());
                        DrawPosition(*documents, *target, *position, readOnly);
                        ImGui::PopID();
                        return;
                    }
                    DrawMutedText("No local transform");
                    ActiveAxis.reset();
                    return;
                }
            }
        }
    }
    ActiveAxis.reset();
    DrawMutedText("Select a node or asset");
}

void EditorPanels::DrawResourceFields(SceneDocumentSession& documents, const scene::NodeRecipe& node, bool readOnly)
{
    const auto component =
        std::ranges::find(node.Components, scene::kSceneRenderableComponent, &scene::ComponentRecipe::Id);
    const auto& selection = documents.Selection();
    if (component == node.Components.end() || !selection)
    {
        return;
    }
    ImGui::PushID(RowId(documents.Root(), *selection).c_str());
    for (const auto& field : component->Fields)
    {
        const auto* resource = std::get_if<scene::ResourceKey>(&field.Data);
        if (resource == nullptr || (field.Id != scene::kSceneMeshField && field.Id != scene::kSceneMaterialField))
        {
            continue;
        }
        ImGui::Button(field.Id == scene::kSceneMeshField ? "Mesh" : "Material", {-1, 0});
        observation::Item(field.Id == scene::kSceneMeshField ? "Mesh" : "Material");
        if (ImGui::BeginItemTooltip())
        {
            if (resource->Product)
            {
                const auto id = AuthorProduct(*resource->Product);
                ImGui::TextUnformatted(std::format("{}:{}", asset_tools::FormatAssetId(id.Asset), id.SubId).c_str());
            }
            else
            {
                ImGui::TextUnformatted(resource->Value.c_str());
            }
            ImGui::EndTooltip();
        }
        if (ImGui::BeginDragDropTarget())
        {
            const auto* payload = ImGui::AcceptDragDropPayload(kAssetPayload);
            if (payload != nullptr && payload->IsDelivery())
            {
                std::uint64_t token{};
                if (payload->DataSize == sizeof(token))
                {
                    std::memcpy(&token, payload->Data, sizeof(token));
                }
                const auto drag = Batch.TakeDrag(token);
                EditDiagnostic.clear();
                if (!drag || readOnly)
                {
                    EditDiagnostic = readOnly ? "The current scene is read-only." : "This drag is no longer active.";
                }
                else
                {
                    const scene::FieldKey key{
                        .Object = *selection,
                        .Component = component->Id,
                        .Field = field.Id,
                    };
                    if (const auto dropped = documents.DropAsset(*drag, key); !dropped)
                    {
                        EditDiagnostic = DescribeEditFailure(dropped.error(), documents.Key());
                    }
                }
                ImGui::SetWindowFocus(EditDiagnostic.empty() ? kInspector : kAssets);
#ifdef PG_EDITOR_ASSET_OBSERVATION
                std::println("editor drop accepted={}", EditDiagnostic.empty());
#endif
            }
            ImGui::EndDragDropTarget();
        }
    }
    ImGui::PopID();
}

void EditorPanels::DrawPosition(SceneDocumentSession& documents, const scene::ResolvedTarget& target,
                                std::array<double, 3> position, bool readOnly)
{
    ImGui::TextUnformatted("Local Position");
    constexpr std::array kLabels{"X", "Y", "Z"};
    std::optional<std::size_t> nextActive;
    for (std::size_t axis = 0; axis < kLabels.size(); ++axis)
    {
        auto& buffer = PositionDraft.at(axis);
        if (ActiveAxis != axis)
        {
            const auto limit = static_cast<std::ptrdiff_t>(buffer.size() - 1);
            const auto output = std::format_to_n(buffer.begin(), limit, "{}", position.at(axis));
            *output.out = '\0';
        }
        // 单行输入在 Enter 时返回确认，Escape 和失焦只结束临时编辑。
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        constexpr auto kEditFlags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll;
        const auto flags = readOnly ? ImGuiInputTextFlags_ReadOnly : kEditFlags;
        if (EditorPlatform::InputText(kLabels.at(axis), nullptr, buffer, flags) && !readOnly)
        {
            EditDiagnostic.clear();
            if (const auto value = ParsePosition(buffer.data()))
            {
                position.at(axis) = *value;
                if (const auto edited = documents.SetLocalPosition(target, position); !edited)
                {
                    EditDiagnostic = DescribeEditFailure(edited.error(), documents.Key());
                }
            }
            else
            {
                EditDiagnostic = "Enter a finite number for local position.";
            }
        }
        if (!readOnly && ImGui::IsItemActive())
        {
            nextActive = axis;
        }
    }
    ActiveAxis = nextActive;
}

namespace
{
using asset_tools::AssetDomain;
using asset_tools::AssetStatus;
using Decision = AssetIdentityDecision;
using Op = AssetEditOperation;

constexpr std::array kDomains{"Engine", "Engine Plugin", "Project", "Project Plugin"};
constexpr std::array kOperations{
    "Import", "Move", "Duplicate", "Delete", "Move outside project", "Repair copy", "Create material",
};
constexpr std::array kDecisions{"", "as new", "restore metadata", "pair ID"};
constexpr std::array kLayers{"Importer", "Project", "Preset", "Preset target", "Asset", "Asset target"};

[[nodiscard]] bool Editable(const AssetRow& row)
{
    return row.Domain == AssetDomain::kProject && row.Key.starts_with("/Game/");
}
[[nodiscard]] bool NeedsDecision(const AssetRow& row)
{
    return Editable(row) && row.MissingSidecar && !row.Previous.IsValid() && row.Status == AssetStatus::kInvalid;
}
[[nodiscard]] const char* StatusName(const AssetRow& row)
{
    if (row.Status == AssetStatus::kConflict)
    {
        return "Conflict";
    }
    if (row.Status == AssetStatus::kValid)
    {
        return "Valid";
    }
    if (NeedsDecision(row))
    {
        return "Needs decision";
    }
    if (row.MissingSidecar && row.Previous.IsValid())
    {
        return "Restore metadata";
    }
    return "Invalid";
}
[[nodiscard]] std::filesystem::path UserPath(std::string_view text)
{
    return {std::u8string(text.begin(), text.end())};
}
} // namespace

void EditorPanels::DrawEntry(const AssetEntry& entry, const std::string& label, SceneDocumentSession* documents)
{
    // 连续拖动同一资源也可能触发双击，不能在第二次按下时就切换 Inspector。
    if (!SelectAssetRow(entry.Key, label, SelectedAsset.Key == entry.Key, entry.Kind == AssetKind::kScene))
    {
        return;
    }
    ActiveAxis.reset();
    EditDiagnostic.clear();
    if (entry.Kind == AssetKind::kScene && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        // 单击反馈已有可能显示。打开请求期间恢复手势前的属性选择。
        if (FirstAssetClick && FirstAssetClick->Key == entry.Key)
        {
            SelectedAsset = std::move(FirstAssetClick->PreviousAsset);
            if (documents != nullptr)
            {
                documents->Select(std::move(FirstAssetClick->PreviousObject));
            }
        }
        FirstAssetClick.reset();
        OpenRequest = SceneOpenRequest{.Key = entry.Key, .Choice = DirtyChoice::kAsk};
        return;
    }
    FirstAssetClick = AssetClick{
        .Key = entry.Key,
        .PreviousAsset = SelectedAsset,
        .PreviousObject = documents != nullptr ? documents->Selection() : std::nullopt,
    };
    SelectedAsset = {.Key = entry.Key, .Id = entry.Id};
}

void EditorPanels::DrawSource(const EditorAssetIndex& assets, const AssetEntry& entry, const SceneWorkspace* workspace)
{
    if (entry.Id.IsValid())
    {
        DrawDiagnostic("ID " + asset_tools::FormatAssetId(entry.Id));
        if (entry.Kind == AssetKind::kScene || entry.Kind == AssetKind::kPrefab ||
            entry.Kind == AssetKind::kInputMapping)
        {
            DrawMutedText("Restart Play to apply changes.");
        }
        if (RuntimeAssets != nullptr && assets.Disk().Snapshot && ImGui::CollapsingHeader("Runtime assets"))
        {
            const auto* source = assets.Disk().Snapshot->FindSourceAt(entry.Key);
            if (source != nullptr)
            {
                for (const auto& product : source->Analysis.Products)
                {
                    ImGui::PushID(&product);
                    auto action = DrawAssetInspection(*RuntimeAssets, product.Id);
                    ImGui::PopID();
                    if (action.Locate)
                    {
                        const auto location = assets.Disk().Snapshot->FindSource(*action.Locate);
                        if (location.size() == 1)
                        {
                            SelectedAsset = {.Key = location.front()->Analysis.Key, .Id = *action.Locate};
                        }
                    }
                    if (action.Retry)
                    {
                        Inspection = std::move(action);
                    }
                }
                if (source->Analysis.Products.empty())
                {
                    DrawMutedText("No runtime product");
                }
            }
            if (entry.Kind == AssetKind::kMesh)
            {
                DrawMutedText("Stop Play before retrying a visible mesh update.");
            }
        }
        for (const auto& location : assets.Author()->DefaultLocations(entry.Id))
        {
            DrawDiagnostic("Default " + location);
        }
    }
    for (const auto& tag : entry.Tags)
    {
        DrawDiagnostic("Tag " + tag);
    }
    for (const auto& issue : entry.Issues)
    {
        DrawDiagnostic(std::format("{} {} {}", issue.Key, issue.Location, issue.Reason));
    }
    if (const auto& size = entry.EffectiveSettings.MaxSize)
    {
        ImGui::SeparatorText("Import settings");
        DrawDiagnostic(std::format("maxSize = {} ({})", size->Value, kLayers.at(std::to_underlying(size->Layer))));
        const auto* source = assets.Disk().Snapshot->FindSourceAt(entry.Key);
        if (source != nullptr)
        {
            for (const auto& layer : source->Analysis.SettingsTrace)
            {
                DrawDiagnostic(std::format("{} {}  {}{}", kLayers.at(std::to_underlying(layer.Layer)), layer.Value,
                                           layer.Key, layer.Location));
            }
        }
    }
    if (workspace == nullptr || !entry.Id.IsValid() || !ImGui::CollapsingHeader("References"))
    {
        return;
    }
    if (ReferenceKey != entry.Key || ReferenceEpoch != assets.Epoch() || ReferenceRevision != workspace->Revision())
    {
        ReferenceKey = entry.Key;
        ReferenceEpoch = assets.Epoch();
        ReferenceRevision = workspace->Revision();
        auto uses = FindAuthorUses(assets, *workspace, entry.Id);
        ReferencesKnown = uses.has_value();
        References = uses ? std::move(*uses) : std::vector<AuthorUse>{};
    }
    if (!ReferencesKnown)
    {
        DrawMutedText("Reference check incomplete. Removal is blocked.");
    }
    else if (References.empty())
    {
        DrawMutedText("No references");
    }
    for (const auto& use : References)
    {
        DrawDiagnostic(std::format("{} {} {}", use.Memory ? "Workspace" : "Disk", use.Key, use.Location));
    }
}

void EditorPanels::DrawImportDecision(const EditorAssetIndex& assets, const std::string& key, bool missing)
{
    const auto queue = [&](AssetIdentityDecision decision, scene::AssetId expected, std::filesystem::path file = {})
    {
        const AssetEdit edit{
            .Operation = Op::kImport,
            .Decision = decision,
            .Source = key,
            .Target = {},
            .External = std::move(file),
            .Expected = expected,
        };
        Batch.Queue(std::span{&edit, 1U}, assets);
    };
    const auto id = assets.PreviousIdentity(key);
    if (missing && !id.IsValid() && ImGui::MenuItem("Import as new"))
    {
        queue(Decision::kNew, {});
    }
    if (id.IsValid())
    {
        DrawDiagnostic("Restore " + asset_tools::FormatAssetId(id));
    }
    else
    {
        EditorPlatform::InputText("##PairId", "Original ID", PairId);
    }
    const auto expected = id.IsValid() ? id : asset_tools::ParseAssetId(PairId.data()).value_or(scene::AssetId{});
    EditorPlatform::InputText("##Sidecar", "Absolute .meta path", External);
    if (ImGui::MenuItem("Restore from .meta", nullptr, false, expected.IsValid() && External.front() != '\0'))
    {
        queue(Decision::kRestore, expected, UserPath(External.data()));
    }
    if (missing && ImGui::MenuItem("Pair with original ID", nullptr, false, expected.IsValid()))
    {
        queue(Decision::kPair, expected);
    }
}

void EditorPanels::DrawBatch(const EditorAssetIndex& assets, bool readOnly)
{
    if (!Batch.Pending().empty())
    {
        const auto& next = Batch.Pending().front();
        DrawDiagnostic(std::format("{} pending   {} {}   {}   {}", Batch.Pending().size(),
                                   kOperations.at(std::to_underlying(next.Operation)),
                                   kDecisions.at(std::to_underlying(next.Decision)), next.Source, next.Target));
        ImGui::BeginDisabled(readOnly);
        if (Batch.AwaitingConfirmation())
        {
            const bool ready = Batch.ReadyToConfirm();
            ImGui::BeginDisabled(!ready);
            if (ImGui::Button("Confirm batch"))
            {
                Batch.Confirm();
            }
            observation::Item("Confirm batch");
            ImGui::EndDisabled();
            if (!ready)
            {
                ImGui::SameLine();
                if (ImGui::Button("Mark remaining unknown sources as new"))
                {
                    std::vector<AssetEdit> decisions;
                    for (const auto& edit : Batch.Pending())
                    {
                        if (edit.Operation == Op::kImport && edit.Decision == Decision::kUnknown &&
                            !edit.Source.empty() && !edit.Expected.IsValid() &&
                            !assets.PreviousIdentity(edit.Source).IsValid())
                        {
                            decisions.emplace_back(edit).Decision = Decision::kNew;
                        }
                    }
                    Batch.Queue(decisions, assets);
                }
                DrawMutedText("Review pending items. Each source needs a decision.");
            }
        }
        else if (!Batch.PathUses().empty())
        {
            for (const auto& use : Batch.PathUses())
            {
                DrawDiagnostic(std::format("Check {}  {}", use.Key, use.Location));
            }
            if (ImGui::Button("Confirm these paths") && !Batch.ConfirmPaths(Batch.PathUses()))
            {
                Batch.Cancel();
            }
        }
        ImGui::EndDisabled();
        if (ImGui::Button("Cancel pending"))
        {
            Batch.Cancel();
        }
        if (!Batch.Pending().empty() && ImGui::TreeNode("Review pending"))
        {
            int row{};
            for (const auto& edit : Batch.Pending())
            {
                ImGui::PushID(row++);
                if (Batch.AwaitingConfirmation() && edit.Operation == Op::kImport && !edit.Source.empty())
                {
                    ImGui::BeginDisabled(readOnly);
                    if (ImGui::SmallButton("Change decision"))
                    {
                        PairId = {};
                        External = {};
                        ImGui::OpenPopup("Decision");
                    }
                    if (ImGui::BeginPopup("Decision"))
                    {
                        ImGui::TextUnformatted(edit.Source.c_str());
                        const auto* entry = assets.FindEntry(edit.Source);
                        const bool missing =
                            entry != nullptr &&
                            std::ranges::contains(entry->Issues, asset_tools::AssetIssueCategory::kMissingSidecar,
                                                  &asset_tools::AssetIssue::Category);
                        DrawImportDecision(assets, edit.Source, missing);
                        ImGui::EndPopup();
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                }
                const auto* const choice = edit.Operation == Op::kImport && edit.Decision == Decision::kUnknown
                                               ? "Undecided"
                                               : kDecisions.at(std::to_underlying(edit.Decision));
                DrawDiagnostic(std::format(
                    "{} {}  {}  {}  {}  {}", kOperations.at(std::to_underlying(edit.Operation)), choice, edit.Source,
                    edit.Target, edit.Expected.IsValid() ? asset_tools::FormatAssetId(edit.Expected) : std::string{},
                    asset_tools::AssetPathUtf8(edit.External)));
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
    }
    if (!Batch.Results().empty() &&
        ImGui::TreeNode(std::format("Batch results ({})###BatchResults", Batch.Results().size()).c_str()))
    {
        for (const auto& result : Batch.Results())
        {
            DrawDiagnostic(std::format("{}   {}", result.Key, result.Reason));
        }
        ImGui::TreePop();
    }
}

void EditorPanels::DrawAssetMenu(const EditorAssetIndex& assets, const AssetRow& row)
{
    if (!Editable(row))
    {
        DrawMutedText("Read only");
        return;
    }
    if (ImGui::SmallButton("Actions"))
    {
        MenuEpoch = assets.Epoch();
        MenuKey = row.Key;
        PairId = {};
        Target = {};
        External = {};
        ImGui::OpenPopup("Edit asset");
    }
#ifdef PG_EDITOR_ASSET_OBSERVATION
    observation::Item("actions:" + row.Key);
#endif
    if (!ImGui::BeginPopup("Edit asset"))
    {
        return;
    }
    if (MenuEpoch != assets.Epoch() || MenuKey != row.Key)
    {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::TextUnformatted(row.Key.c_str());
    const auto queue = [&](const char* label, AssetEdit edit)
    {
        if (ImGui::MenuItem(label))
        {
            Batch.Queue(std::span{&edit, 1U}, assets);
        }
        observation::Item(label);
    };
    if (row.Status == AssetStatus::kConflict)
    {
        queue("Assign new ID to this copy",
              {.Operation = Op::kRepairCopy, .Source = row.Key, .Target = {}, .Expected = row.Id});
    }
    else if (row.Status == AssetStatus::kInvalid && (row.Kind == AssetKind::kTexture || row.Kind == AssetKind::kMesh))
    {
        DrawImportDecision(assets, row.Key, row.MissingSidecar);
    }
    else if (row.Status == AssetStatus::kValid)
    {
        EditorPlatform::InputText("##Target", "New /Game/... path", Target);
        observation::Item("Target");
        const auto destination = [&](Op op)
        { return AssetEdit{.Operation = op, .Source = row.Key, .Target = Target.data(), .Expected = row.Id}; };
        ImGui::BeginDisabled(Target.front() == '\0');
        if (row.Kind == AssetKind::kTexture)
        {
            queue("Create base color material", destination(Op::kCreateMaterial));
        }
        queue("Move / rename", destination(Op::kMove));
        queue("Duplicate", destination(Op::kCopy));
        ImGui::EndDisabled();
        queue("Delete", {.Operation = Op::kDelete, .Source = row.Key, .Target = {}, .Expected = row.Id});
    }
    else
    {
        DrawMutedText("Repair the source and refresh.");
    }
    ImGui::EndPopup();
}

void EditorPanels::DrawAuthorRows(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly)
{
    ImGui::SameLine();
    if (ImGui::Button("Filters"))
    {
        ImGui::OpenPopup("Asset filters");
    }
    if (ImGui::BeginPopup("Asset filters"))
    {
        ImGui::Combo("Kind", &KindFilter,
                     "Any\0Unknown\0Scene\0Prefab\0Input mapping\0Material\0Import preset\0Mesh\0Texture\0");
        ImGui::Combo("Status", &StatusFilter, "Any\0Valid\0Invalid\0Conflict\0");
        ImGui::Combo("Domain", &DomainFilter, "Any\0Engine\0Engine Plugin\0Project\0Project Plugin\0");
        EditorPlatform::InputText("##IdFilter", "Exact asset ID", IdFilter);
        EditorPlatform::InputText("##TagFilter", "Tag", TagFilter);
        if (ImGui::Button("Reset filters"))
        {
            KindFilter = 0;
            StatusFilter = 0;
            DomainFilter = 0;
            IdFilter = {};
            TagFilter = {};
        }
        ImGui::EndPopup();
    }
    AssetQuery query;
    query.Name = Query.data();
    if (KindFilter > 0)
    {
        query.Kind = static_cast<AssetKind>(KindFilter - 1);
    }
    if (StatusFilter > 0)
    {
        query.Status = static_cast<AssetStatus>(StatusFilter - 1);
    }
    if (DomainFilter > 0)
    {
        query.Domain = static_cast<AssetDomain>(DomainFilter - 1);
    }
    if (IdFilter.front() != '\0')
    {
        query.Id = asset_tools::ParseAssetId(IdFilter.data()).value_or(scene::AssetId{});
    }
    query.Tag = TagFilter.data();
    if (RowEpoch != assets.Epoch() || query != Filter)
    {
        RowEpoch = assets.Epoch();
        Filter = std::move(query);
        AuthorRows = Filter.Id && !Filter.Id->IsValid() ? std::vector<AssetRow>{} : assets.SearchAuthor(Filter);
    }
    ImGui::SameLine();
    const bool locked =
        !Batch.Pending().empty() && (!Batch.AwaitingConfirmation() || Batch.Pending().front().Operation != Op::kImport);
    ImGui::BeginDisabled(readOnly || locked);
    if (ImGui::Button("Review missing metadata"))
    {
        std::vector<AssetEdit> edits;
        for (const auto& row : AuthorRows)
        {
            if (Editable(row) && row.MissingSidecar && row.Status == AssetStatus::kInvalid)
            {
                edits.push_back({
                    .Operation = Op::kImport,
                    .Decision = Decision::kUnknown,
                    .Source = row.Key,
                    .Target = {},
                    .Expected = row.Previous,
                });
            }
        }
        Batch.Queue(edits, assets);
    }
    ImGui::SameLine();
    if (ImGui::Button("Import file"))
    {
        External = {};
        Target = {};
        ImGui::OpenPopup("Import external");
    }
    observation::Item("Import file");
    if (ImGui::BeginPopup("Import external"))
    {
        EditorPlatform::InputText("##From", "Absolute source path", External);
        observation::Item("From");
        EditorPlatform::InputText("##To", "New /Game/... path", Target);
        observation::Item("To");
        if (ImGui::MenuItem("Import as new"))
        {
            const std::array entry{
                AssetEdit{
                    .Operation = Op::kImport,
                    .Decision = Decision::kNew,
                    .Source = {},
                    .Target = Target.data(),
                    .External = UserPath(External.data()),
                },
            };
            Batch.Queue(entry, assets);
        }
        observation::Item("Import as new");
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    DrawBatch(assets, readOnly);
    for (const auto& path : assets.RecoveryFiles())
    {
        DrawDiagnostic("Check recovery file " + asset_tools::AssetPathUtf8(path));
    }
    if (!assets.Disk().Issues.empty() && ImGui::TreeNode("Asset diagnostics"))
    {
        for (const auto& issue : assets.Disk().Issues)
        {
            DrawDiagnostic(std::format("{} {} {}", issue.Key, issue.Location, issue.Reason));
        }
        ImGui::TreePop();
    }
    if (AuthorRows.empty())
    {
        DrawMutedText("No matching assets");
    }
    if (!ImGui::BeginTable("Author assets", 5, ImGuiTableFlags_Resizable))
    {
        return;
    }
    ImGui::TableSetupColumn("Source");
    ImGui::TableSetupColumn("Kind");
    ImGui::TableSetupColumn("Domain");
    ImGui::TableSetupColumn("Status");
    ImGui::TableSetupColumn("Edit");
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(AuthorRows.size()));
    while (clipper.Step())
    {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
        {
            const auto& row = AuthorRows.at(static_cast<std::size_t>(i));
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            DrawEntry(row, row.Key, documents);
            observation::Item(row.Key);
            if (documents != nullptr && !readOnly && ImGui::IsItemActivated())
            {
                Batch.ArmDrag(documents->BeginAssetDrag(row.Key));
            }
            if (const auto token = Batch.DragToken(); token != 0 && ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload(kAssetPayload, &token, sizeof(token), ImGuiCond_Once);
                ImGui::TextUnformatted(row.Key.c_str());
                ImGui::EndDragDropSource();
            }
            else if (token == 0 && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            {
                if (readOnly)
                {
                    EditDiagnostic = "Refresh the index and return to edit mode before dragging.";
                }
                else
                {
                    EditDiagnostic = documents == nullptr || !documents->Root().IsValid()
                                         ? "Open a scene before dragging."
                                         : "This source has no valid, unique primary product.";
                }
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(AssetKindName(row.Kind));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.Domain ? kDomains.at(std::to_underlying(*row.Domain)) : "Unknown");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(StatusName(row));
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(readOnly || locked ||
                                 (!Batch.Pending().empty() && row.Status != AssetStatus::kInvalid));
            DrawAssetMenu(assets, row);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

void EditorPanels::DrawAssets(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly)
{
    ImGui::SetNextItemWidth(235.0F * ImGui::GetStyle().FontScaleDpi);
    constexpr const char* kSearch = "##AssetSearch";
    // 预编辑不写入查询缓冲，ImGui 仍会把空字段的提示画在组合串下方。
    const bool composing = ImGui::GetActiveID() == ImGui::GetID(kSearch) && EditorPlatform::HasPreedit();
    EditorPlatform::InputText(kSearch, composing ? nullptr : "Search assets", Query);
    observation::Item("AssetSearch");
    ImGui::SameLine();
    RefreshRequested |= ImGui::Button("Refresh");
    if (const auto* selected = assets.FindEntry(SelectedAsset.Key);
        selected != nullptr && selected->Kind == AssetKind::kScene)
    {
        ImGui::SameLine();
        if (ImGui::Button("Open scene"))
        {
            OpenRequest = SceneOpenRequest{.Key = selected->Key, .Choice = DirtyChoice::kAsk};
        }
    }
    DrawDiagnostic(RefreshDiagnostic);
    if (assets.Author() != nullptr)
    {
        DrawAuthorRows(assets, documents, readOnly || assets.Disk().Stale);
        return;
    }
    if (assets.Entries().empty())
    {
        DrawMutedText("No assets");
    }
}

void EditorPanels::DrawOpenDecision()
{
    if (std::exchange(OpenDecision, false))
    {
        ImGui::OpenPopup(kDirtyDecision);
    }
    if (PendingDecision && ImGui::BeginPopupModal(kDirtyDecision, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Save changes before opening");
        ImGui::TextUnformatted(PendingDecision->c_str());
        const auto choose = [&](const char* label, DirtyChoice choice)
        {
            if (ImGui::Button(label))
            {
                OpenRequest = SceneOpenRequest{.Key = *PendingDecision, .Choice = choice};
                ImGui::CloseCurrentPopup();
            }
        };
        choose("Save", DirtyChoice::kSave);
        ImGui::SameLine();
        choose("Discard", DirtyChoice::kDiscard);
        ImGui::SameLine();
        choose("Cancel", DirtyChoice::kCancel);
        ImGui::EndPopup();
    }
}

void EditorPanels::DrawCloseDecision(bool confirmClose, SceneDocumentSession* documents)
{
    if (!confirmClose || documents == nullptr)
    {
        return;
    }
    constexpr auto kCloseDecision = "Close editor?";
    if (!ImGui::IsPopupOpen(kCloseDecision))
    {
        ImGui::OpenPopup(kCloseDecision);
    }
    if (ImGui::BeginPopupModal(kCloseDecision, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted("Save changes before closing?");
        DrawDiagnostic(documents->Key());
        const auto choose = [&](const char* label, DirtyChoice choice)
        {
            if (ImGui::Button(label))
            {
                CloseChoice = choice;
                ImGui::CloseCurrentPopup();
            }
        };
        choose("Save", DirtyChoice::kSave);
        ImGui::SameLine();
        choose("Discard", DirtyChoice::kDiscard);
        ImGui::SameLine();
        choose("Cancel", DirtyChoice::kCancel);
        ImGui::EndPopup();
    }
}

void EditorPanels::ShowOpenResult(std::string_view key, const EditorOpenResult& result)
{
    OpenDiagnostic.clear();
    PendingDecision.reset();
    switch (result.State)
    {
    case EditorOpenState::kOpened:
        ReferenceKey.clear();
        HierarchyRevision.reset();
        EditDiagnostic.clear();
        PlayDiagnostic.clear();
        [[fallthrough]];
    case EditorOpenState::kFocused:
        FocusScene = true;
        SelectedAsset = {};
        ActiveAxis.reset();
        return;
    case EditorOpenState::kNeedsDecision:
        PendingDecision = key;
        OpenDecision = true;
        return;
    case EditorOpenState::kStopPlay:
        OpenDiagnostic = "Stop play before opening another scene.";
        return;
    case EditorOpenState::kRetiring:
        OpenDiagnostic = "The previous preview is closing. Try opening again.";
        return;
    case EditorOpenState::kRetained:
        break;
    }
    if (result.AssetFailure)
    {
        OpenDiagnostic = DescribeAssetIssue(*result.AssetFailure);
    }
    else if (result.EditFailure)
    {
        OpenDiagnostic = DescribeEditFailure(*result.EditFailure, key);
    }
    else if (result.PreviewFailure && result.PreviewFailure->Failure)
    {
        const auto cause = *result.PreviewFailure->Failure;
        OpenDiagnostic = std::format("Could not prepare {} ({:x}/{})", key, cause.Domain().Value(), cause.Code());
    }
}

bool EditorPanels::TakeRefreshRequest() noexcept { return std::exchange(RefreshRequested, false); }
std::optional<SceneOpenRequest> EditorPanels::TakeOpenRequest() { return std::exchange(OpenRequest, std::nullopt); }
std::optional<PlayAction> EditorPanels::TakePlayAction() { return std::exchange(PlayRequest, std::nullopt); }
InspectorAction EditorPanels::TakeInspectorAction() { return std::exchange(Inspection, {}); }
std::optional<DirtyChoice> EditorPanels::TakeCloseChoice() { return std::exchange(CloseChoice, std::nullopt); }

void EditorPanels::ShowSaveResult(std::string_view key, const std::expected<void, EditorSaveError>& result)
{
    EditDiagnostic.clear();
    if (!result)
    {
        const auto* issue = std::get_if<AssetIssue>(&result.error());
        EditDiagnostic = issue != nullptr ? DescribeAssetIssue(*issue)
                                          : DescribeEditFailure(std::get<EditError>(result.error()), key);
        std::println(stderr, "Scene save failed [{}]: {}", key, EditDiagnostic);
    }
}

void EditorPanels::ShowPlayDiagnostic(std::string diagnostic) { PlayDiagnostic = std::move(diagnostic); }
void EditorPanels::ShowPlayConflict(const AssetIssue& issue) { PlayDiagnostic = DescribeAssetIssue(issue); }

void EditorPanels::ShowAuthorError(std::string diagnostic)
{
    RefreshDiagnostic = std::move(diagnostic);
    Batch.Cancel();
}

void EditorPanels::ShowRefreshResult()
{
    RefreshDiagnostic.clear();
    HierarchyRevision.reset();
}
} // namespace pg::editor
