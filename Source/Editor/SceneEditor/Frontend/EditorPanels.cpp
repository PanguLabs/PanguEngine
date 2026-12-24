#include "EditorPanels.h"
#include "EditorInput.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include <EditorAssetIndex.h>
#include <PanguPlatform.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <expected>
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
[[nodiscard]] bool AssetRow(std::string_view key, const std::string& label, bool selected)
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
    const bool pressed =
        ImGui::Selectable("##Row", selected, ImGuiSelectableFlags_AllowDoubleClick, {0.0F, ImGui::GetTextLineHeight()});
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
        return "The current scene source location changed.";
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
                            std::string_view previewDiagnostic, EditorPlay::State play, bool confirmClose)
{
    const bool readOnly = play != EditorPlay::State::kEditing || confirmClose;
    if (!SelectedAsset.empty() && assets.FindEntry(SelectedAsset) == nullptr)
    {
        SelectedAsset.clear();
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
        DrawAssets(assets, documents);
    }
    ImGui::End();

    if (ImGui::Begin(kInspector))
    {
        DrawInspector(assets, documents, readOnly);
    }
    else
    {
        ActiveAxis.reset();
    }
    ImGui::End();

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
    const bool dirty = workspace != nullptr && workspace->IsDirty(documents->Root());
    const bool editing = play == EditorPlay::State::kEditing;
    const bool canSave = dirty && editing && !confirmClose && !EditorPlatform::HasPreedit();
    // ImGui 在下一帧应用快捷键路由，文档干净时也要注册。
    const bool saveShortcut = SaveShortcut();
    ImGui::BeginDisabled(!canSave);
    const bool saveButton = ImGui::Button("Save");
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
        ImGui::EndDisabled();
    }
    if (workspace != nullptr)
    {
        ImGui::SameLine();
        const auto title = std::format("{}{}", documents->Key(), workspace->IsDirty(documents->Root()) ? " *" : "");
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
        if (row.Target && documents.Selection() == key && SelectedAsset.empty())
        {
            flags |= ImGuiTreeNodeFlags_Selected;
        }
        // NOLINTEND(bugprone-signed-bitwise)
        // Dear ImGui 的带独立 ID 树节点以 C 格式串接收显示名。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
        const bool expanded = ImGui::TreeNodeEx(RowId(documents.Root(), key).c_str(), flags, "%s", row.Name.c_str());
        if (row.Target && ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
        {
            if (documents.Selection() != key || !SelectedAsset.empty())
            {
                ActiveAxis.reset();
                EditDiagnostic.clear();
            }
            SelectedAsset.clear();
            documents.Select(key);
        }
        if (expanded && !leaf)
        {
            stack.push_back(Children.equal_range(key));
        }
    }
}

void EditorPanels::DrawInspector(const EditorAssetIndex& assets, SceneDocumentSession* documents, bool readOnly)
{
    if (const auto* selectedAsset = assets.FindEntry(SelectedAsset))
    {
        ActiveAxis.reset();
        ImGui::TextUnformatted(AssetKindName(selectedAsset->Kind));
        DrawDiagnostic(selectedAsset->Key);
        if (!selectedAsset->Exists)
        {
            DrawMutedText("Missing source file");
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

void EditorPanels::DrawAssets(const EditorAssetIndex& assets, SceneDocumentSession* documents)
{
    ImGui::SetNextItemWidth(235.0F * ImGui::GetStyle().FontScaleDpi);
    constexpr const char* kSearch = "##AssetSearch";
    // 预编辑不写入查询缓冲，ImGui 仍会把空字段的提示画在组合串下方。
    const bool composing = ImGui::GetActiveID() == ImGui::GetID(kSearch) && EditorPlatform::HasPreedit();
    EditorPlatform::InputText(kSearch, composing ? nullptr : "Search assets", Query);
    ImGui::SameLine();
    RefreshRequested |= ImGui::Button("Refresh");
    if (const auto* selected = assets.FindEntry(SelectedAsset);
        selected != nullptr && selected->Kind == AssetKind::kScene)
    {
        ImGui::SameLine();
        if (ImGui::Button("Open scene"))
        {
            OpenRequest = SceneOpenRequest{.Key = selected->Key, .Choice = DirtyChoice::kAsk};
        }
    }
    DrawDiagnostic(RefreshDiagnostic);
    if (!assets.Issues().empty() && ImGui::CollapsingHeader("Asset diagnostics"))
    {
        for (const auto& issue : assets.Issues())
        {
            DrawDiagnostic(DescribeAssetIssue(issue));
        }
    }
    const auto drawEntry = [&](const AssetEntry& entry, std::string_view name)
    {
        const auto label =
            std::format("{}   {}{}", name, AssetKindName(entry.Kind), entry.Exists ? "" : " (Missing source file)");
        if (!AssetRow(entry.Key, label, SelectedAsset == entry.Key))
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
        // 在单击实际改变所属资源之前记录属性选择。
        FirstAssetClick = AssetClick{
            .Key = entry.Key,
            .PreviousAsset = SelectedAsset,
            .PreviousObject = documents != nullptr ? documents->Selection() : std::nullopt,
        };
        SelectedAsset = entry.Key;
    };
    if (Query.front() != '\0')
    {
        if (CachedQuery != Query.data())
        {
            CachedQuery = Query.data();
            SearchResults = assets.Search(CachedQuery);
        }
        if (SearchResults.empty())
        {
            DrawMutedText("No matching assets");
        }
        for (const auto& entry : SearchResults)
        {
            drawEntry(entry, entry.Key);
        }
        return;
    }
    if (!Directory.empty() && ImGui::Button("Up"))
    {
        const auto slash = Directory.find_last_of('/');
        Directory = slash == std::string::npos ? "" : Directory.substr(0, slash);
    }
    if (!Directory.empty())
    {
        ImGui::SameLine();
    }
    const auto directoryLabel = Directory.empty() ? std::string{"Assets/"} : "Assets/" + Directory + '/';
    ImGui::TextUnformatted(directoryLabel.c_str());
    const auto prefix = Directory.empty() ? std::string{} : Directory + '/';
    std::set<std::string_view> folders;
    for (const auto& entry : assets.Entries())
    {
        if (!entry.Key.starts_with(prefix))
        {
            continue;
        }
        const auto relative = std::string_view{entry.Key}.substr(prefix.size());
        const auto slash = relative.find('/');
        if (slash != std::string_view::npos)
        {
            folders.insert(relative.substr(0, slash));
        }
    }
    for (const auto folder : folders)
    {
        const auto label = std::string{folder} + '/';
        if (AssetRow(prefix + label, label, false))
        {
            Directory = prefix + std::string{folder};
        }
    }
    for (const auto& entry : assets.Entries())
    {
        if (entry.Key.starts_with(prefix))
        {
            const auto relative = std::string_view{entry.Key}.substr(prefix.size());
            if (!relative.contains('/'))
            {
                drawEntry(entry, relative);
            }
        }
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
        HierarchyRevision.reset();
        EditDiagnostic.clear();
        PlayDiagnostic.clear();
        [[fallthrough]];
    case EditorOpenState::kFocused:
        FocusScene = true;
        SelectedAsset.clear();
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

void EditorPanels::ShowRefreshResult(const std::expected<void, AssetIssue>& result)
{
    RefreshDiagnostic = result ? std::string{} : DescribeAssetIssue(result.error());
    if (result)
    {
        CachedQuery.clear();
        SearchResults.clear();
        HierarchyRevision.reset();
    }
}
} // namespace pg::editor
