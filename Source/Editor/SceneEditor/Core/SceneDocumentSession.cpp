#include "SceneDocumentSession.h"

#include "EditorAssetIndex.h"
#include "ScenePlaySession.h"
#include "SceneWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <HostOperation.h>
#include <ModuleIdentity.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
using Position = std::array<double, 3>;
using Json = nlohmann::json;

[[nodiscard]] std::string AuthorKey(const asset_tools::AuthorProject& project, std::string_view key)
{
    if (!asset::detail::IsValidUtf8(key) || key.contains('\0') || key.contains('\\') || key.contains("//"))
    {
        return {};
    }
    for (const auto& mount : project.Scan().Mounts)
    {
        const auto& prefix = mount.VirtualPrefix;
        if (!key.starts_with(prefix) || !key.substr(prefix.size()).starts_with('/'))
        {
            continue;
        }
        const auto tail = key.substr(prefix.size() + 1);
        const std::filesystem::path relative(std::u8string(tail.begin(), tail.end()));
        if (!asset_tools::HasPortableAssetPath(relative) || relative.lexically_normal() != relative)
        {
            return {};
        }
        return prefix + "/" + asset_tools::AssetPathUtf8(std::filesystem::path(asset_tools::FoldAssetPath(relative)));
    }
    return {};
}

[[nodiscard]] bool WritableSource(const asset_tools::AuthorProject& project, const asset_tools::FileRecord& file)
{
    // 当前宿主只授予实体 Project/Assets。虚拟挂载配置和链接不能扩大授权。
    if (file.MountPrefix != "/Game" || file.Root != project.ProjectRoot() / "Assets")
    {
        return false;
    }
    const auto selection = project.Selection();
    const auto mount = std::ranges::find(selection.Mounts, file.MountPrefix, &asset_tools::AssetMount::VirtualPrefix);
    return mount != selection.Mounts.end() && mount->PhysicalRoot == file.Root &&
           std::ranges::any_of(selection.Domains.Owners,
                               [&](const auto& policy)
                               {
                                   return policy.Enabled && policy.Owner.Id == mount->Owner &&
                                          policy.Owner.Domain == asset_tools::AssetDomain::kProject;
                               });
}

[[nodiscard]] std::expected<scene::AssetId, AssetIssue>
AuthorRoot(const EditorAssetIndex& assets, const std::filesystem::path& projectRoot, const std::string& key)
{
    const auto* author = assets.Author();
    const auto& disk = assets.Disk();
    const auto fail = [&](AssetIssueReason reason)
    { return std::unexpected(AssetIssue{.Reason = reason, .Paths = {key}, .Native = {}}); };
    if (author == nullptr || author->ProjectRoot() != projectRoot || disk.Stale || !disk.Snapshot || key.empty())
    {
        return fail(AssetIssueReason::kInvalidPath);
    }
    const auto* entry = assets.FindEntry(key);
    if (entry == nullptr)
    {
        return fail(AssetIssueReason::kMissing);
    }
    if (entry->Kind != AssetKind::kScene)
    {
        return fail(AssetIssueReason::kNotScene);
    }
    if (!entry->Id.IsValid())
    {
        return fail(AssetIssueReason::kInvalidDocument);
    }
    if (disk.Snapshot->FindSource(entry->Id).size() != 1)
    {
        AssetIssue conflict{.Reason = AssetIssueReason::kDuplicateIdentity, .Id = entry->Id, .Paths = {}, .Native = {}};
        for (const auto* source : disk.Snapshot->FindSource(entry->Id))
        {
            conflict.Paths.push_back(source->Analysis.Key);
        }
        std::ranges::sort(conflict.Paths);
        return std::unexpected(std::move(conflict));
    }
    return entry->Id;
}
constexpr std::size_t kTranslationOffset =
    scene::AffineTransform::kDimension * (scene::AffineTransform::kDimension - 1);

[[nodiscard]] std::optional<Json> LocalMatrix(const scene::NodeRecipe& node)
{
    const auto component =
        std::ranges::find(node.Components, scene::kSceneSpatialComponent, &scene::ComponentRecipe::Id);
    if (component == node.Components.end())
    {
        return std::nullopt;
    }
    const auto field = std::ranges::find(component->Fields, scene::kSceneLocalTransformField, &scene::FieldRecipe::Id);
    if (field == component->Fields.end() || field->Type != scene::kSceneAffineType)
    {
        return std::nullopt;
    }
    const auto* literal = std::get_if<std::string>(&field->Data);
    if (literal == nullptr)
    {
        return std::nullopt;
    }
    // 合成器已校验仿射矩阵。保留其他分量的 JSON 数值类型，避免整数经过 double 再舍入。
    auto matrix = Json::parse(*literal, nullptr, false);
    if (!matrix.is_array() ||
        matrix.size() != scene::AffineTransform::kDimension * scene::AffineTransform::kDimension ||
        !std::ranges::all_of(matrix, &Json::is_number))
    {
        return std::nullopt;
    }
    return matrix;
}

[[nodiscard]] Position Translation(const Json& matrix)
{
    Position result{};
    for (std::size_t axis = 0; axis < result.size(); ++axis)
    {
        result.at(axis) = matrix.at(kTranslationOffset + axis).get<double>();
    }
    return result;
}
} // namespace

struct SceneDocumentSession::Document
{
    Document(scene::AssetId root, std::string key, const scene::FieldSchema& schema)
        : Root(root)
        , Key(std::move(key))
        , Workspace(schema)
    {
    }

    scene::AssetId Root;
    std::string Key;
    SceneWorkspace Workspace;
    ScenePlaySession Play;
    scene::Composition Authoring;
    std::uint64_t AuthoringRevision{};
};

SceneDocumentSession::SceneDocumentSession(engine::EngineHost& host, const EditorAssetIndex& assets,
                                           std::filesystem::path projectRoot, scene::FieldSchema schema,
                                           module::ModuleId project)
    : Host(host)
    , Assets(assets)
    , ProjectRoot(std::move(projectRoot))
    , Schema(std::move(schema))
    , Project(project)
{
}

SceneDocumentSession::~SceneDocumentSession() = default;

EditorOpenResult SceneDocumentSession::OpenScene(std::string_view key, DirtyChoice choice)
{
    if (choice == DirtyChoice::kCancel)
    {
        return {};
    }
    const auto* author = Assets.Author();
    const auto canonical = author != nullptr ? AuthorKey(*author, key) : std::string{};
    if (Current && author != nullptr && !canonical.empty() && Key() == canonical)
    {
        if (const auto conflict = CurrentIdentityConflict())
        {
            return {.AssetFailure = *conflict};
        }
        return {.State = EditorOpenState::kFocused};
    }
    if (Current && Current->Play.HasPlay())
    {
        return {.State = EditorOpenState::kStopPlay};
    }
    if (Retiring)
    {
        return {.State = EditorOpenState::kRetiring};
    }
    if (IsDirty())
    {
        if (choice == DirtyChoice::kAsk)
        {
            return {.State = EditorOpenState::kNeedsDecision};
        }
        if (choice == DirtyChoice::kSave)
        {
            if (const auto saved = Save(); !saved)
            {
                if (const auto* failure = std::get_if<AssetIssue>(&saved.error()))
                {
                    return {.AssetFailure = *failure};
                }
                return {.EditFailure = std::get<EditError>(saved.error())};
            }
        }
    }

    const auto root = AuthorRoot(Assets, ProjectRoot, canonical);
    if (!root)
    {
        return {.AssetFailure = root.error()};
    }
    const auto entries = Assets.Entries();
    const auto selected = std::ranges::find(entries, *root, &AssetEntry::Id);
    auto candidate = std::make_unique<Document>(*root, selected->Key, Schema);
    candidate->Workspace.AuthorProjectId = author->ProjectId();
    candidate->Workspace.BindAuthorIndex(Assets);
    // 只读项目仍允许查看。写入必须有单独的宿主授权。
    const bool bound = candidate->Workspace.BindAssetEditHost(ProjectRoot).has_value();
    for (const auto& entry : entries)
    {
        if (!entry.Id.IsValid() || (entry.Kind != AssetKind::kScene && entry.Kind != AssetKind::kPrefab))
        {
            continue;
        }
        const auto kind = entry.Kind == AssetKind::kScene ? scene::DocumentKind::kScene : scene::DocumentKind::kPrefab;
        const auto& disk = *Assets.Disk().Snapshot;
        const auto files = disk.FindFile(entry.Key);
        if (files.size() != 1 || disk.FindSource(entry.Id).size() != 1 ||
            files.front()->Role != asset_tools::FileRole::kNativeSource)
        {
            if (entry.Id == *root)
            {
                return {
                    .AssetFailure =
                        AssetIssue{
                            .Reason = AssetIssueReason::kInvalidDocument,
                            .Id = *root,
                            .Paths = {entry.Key},
                            .Native = {},
                        },
                };
            }
            continue;
        }
        const auto& file = *files.front();
        const auto path = file.Root / file.OriginalPath;
        const auto registered = candidate->Workspace.Register(entry.Id, path, kind);
        if (!registered)
        {
            return {.EditFailure = registered.error()};
        }
        auto& binding = candidate->Workspace.Documents.at(entry.Id);
        binding.Origin = file;
        binding.OriginEpoch = Assets.Epoch();
        // 同一轮索引尚未刷新时，沿用本会话刚保存的身份和摘要，加载仍按磁盘核对。
        if (Current && Current->Workspace.AuthorProjectId == candidate->Workspace.AuthorProjectId)
        {
            const auto& previous = Current->Workspace.Documents;
            if (const auto old = previous.find(entry.Id); old != previous.end() &&
                                                          old->second.OriginEpoch == binding.OriginEpoch &&
                                                          old->second.Path == path && old->second.Origin)
            {
                binding.Origin = old->second.Origin;
            }
        }
        binding.Writable = bound && WritableSource(*author, file);
        if (entry.Id == *root)
        {
            if (const auto opened = candidate->Workspace.Open(*root, path); !opened)
            {
                return {.EditFailure = opened.error()};
            }
        }
    }
    scene::SceneReport preview;
    if (const auto opened = candidate->Play.OpenPreview(Host, candidate->Workspace, *root, preview, Project); !opened)
    {
        if (preview.CleanupFailure)
        {
            Retiring = std::move(candidate);
        }
        return {.PreviewFailure = std::move(preview)};
    }
    Retiring = std::exchange(Current, std::move(candidate));
    // 文档切换和重新创建编辑器会话都不能复用旧拖动，即使根 ID、修订和索引完全相同。
    static std::atomic<std::uint64_t> nextSession{1};
    SessionNumber = nextSession.fetch_add(1, std::memory_order_relaxed);
    SelectedObject.reset();
    return {.State = EditorOpenState::kOpened};
}

std::optional<AssetIssue> SceneDocumentSession::CurrentIdentityConflict() const
{
    if (!Current)
    {
        return std::nullopt;
    }
    const auto root = AuthorRoot(Assets, ProjectRoot, std::string(Key()));
    if (!root)
    {
        return root.error();
    }
    if (*root != Current->Root || Assets.Author()->ProjectId() != Current->Workspace.AuthorProjectId)
    {
        return AssetIssue{
            .Reason = AssetIssueReason::kInvalidDocument,
            .Id = Current->Root,
            .Paths = {std::string(Key())},
            .Native = {},
        };
    }
    return {};
}

bool SceneDocumentSession::IsDirty() const
{
    return Current &&
           std::ranges::any_of(Current->Workspace.Documents, [](const auto& row) { return row.second.IsDirty(); });
}

bool SceneDocumentSession::VerifyAuthorDocument(scene::AssetId id, bool writing) const
{
    const auto& documents = Current->Workspace.Documents;
    const auto found = documents.find(id);
    if (found == documents.end())
    {
        return false;
    }
    const auto& entry = found->second;
    if (!entry.Origin || (writing && !entry.Writable))
    {
        return false;
    }
    const auto& origin = *entry.Origin;
    const auto& disk = *Assets.Disk().Snapshot;
    const auto files = disk.FindFile(origin.Key);
    const auto sources = disk.FindSource(id);
    return files.size() == 1 && sources.size() == 1 && sources.front()->Analysis.Key == origin.Key &&
           files.front()->Root / files.front()->OriginalPath == entry.Path &&
           (!writing || WritableSource(*Assets.Author(), *files.front())) && asset_tools::VerifyAssetInput(origin);
}

std::expected<void, EditorSaveError> SceneDocumentSession::Save()
{
    if (!Current)
    {
        return std::unexpected(
            EditError{.Reason = EditErrorReason::kNotOpen, .Document = {}, .Content = {}, .Collision = {}});
    }
    auto& workspace = Current->Workspace;
    const auto changed = [](scene::AssetId id)
    {
        return std::unexpected(EditError{
            .Reason = EditErrorReason::kVersionChanged,
            .Document = id,
            .Content = {},
            .Collision = {},
        });
    };
    if (CurrentIdentityConflict())
    {
        return changed(Current->Root);
    }
    std::vector<scene::AssetId> pending;
    for (const auto& [id, entry] : workspace.Documents)
    {
        if (entry.IsDirty())
        {
            pending.push_back(id);
        }
    }
    if (pending.empty())
    {
        pending.push_back(Current->Root);
    }
    // 先检查所有待保存文档，已知的 Prefab 冲突不能让根场景提前落盘。
    // 每个文件在原子替换之前仍须按当前写保护复核。
    for (const auto id : pending)
    {
        if (!VerifyAuthorDocument(id, true))
        {
            return changed(id);
        }
    }
    for (const auto id : pending)
    {
        if (const auto saved = workspace.Save(id); !saved)
        {
            return std::unexpected(saved.error());
        }
        workspace.Documents.at(id).OriginEpoch = Assets.Epoch();
    }
    return {};
}

const scene::Composition* SceneDocumentSession::AuthoringScene()
{
    if (!Current)
    {
        return nullptr;
    }
    const auto revision = Current->Play.PreviewRevision();
    if (Current->AuthoringRevision != revision)
    {
        Current->Authoring = Current->Workspace.Preview(Current->Root);
        Current->AuthoringRevision = revision;
    }
    return &Current->Authoring;
}

std::optional<Position> SceneDocumentSession::LocalPosition(const scene::NodeRecipe& node)
{
    const auto matrix = LocalMatrix(node);
    return matrix.transform(Translation);
}

Status SceneDocumentSession::SetLocalPosition(const scene::ResolvedTarget& target, Position position)
{
    const auto failure = [this](EditErrorReason reason) -> Status
    { return std::unexpected(EditError{.Reason = reason, .Document = Root(), .Content = {}, .Collision = {}}); };
    const auto* authoring = AuthoringScene();
    if (authoring == nullptr)
    {
        return failure(EditErrorReason::kNotOpen);
    }
    if (!std::ranges::all_of(position, [](double axis) { return std::isfinite(axis); }))
    {
        return failure(EditErrorReason::kInvalidOperation);
    }
    const auto& instances = authoring->Recipe.Instances;
    const auto instance = std::ranges::find(instances, target.Instance, &scene::InstanceRecipe::Placement);
    if (instance == instances.end())
    {
        return failure(EditErrorReason::kInvalidOperation);
    }
    const auto node = std::ranges::find(instance->Nodes, target.Object, &scene::NodeRecipe::Key);
    if (node == instance->Nodes.end())
    {
        return failure(EditErrorReason::kInvalidOperation);
    }
    auto matrix = LocalMatrix(*node);
    if (!matrix)
    {
        return failure(EditErrorReason::kInvalidOperation);
    }
    const auto previous = Translation(*matrix);
    if (previous == position)
    {
        return {};
    }
    for (std::size_t axis = 0; axis < position.size(); ++axis)
    {
        if (previous.at(axis) != position.at(axis))
        {
            matrix->at(kTranslationOffset + axis) = position.at(axis);
        }
    }
    auto path = target.Instance;
    path.append_range(target.Object.Placements);
    const auto root = Root();
    return Current->Workspace.Apply({
        .Document = root,
        .Operations = {{
            .Document = root,
            .Change =
                SetField{
                    .Key =
                        {
                            .Object = {.Placements = std::move(path), .Node = target.Object.Node},
                            .Component = scene::kSceneSpatialComponent,
                            .Field = scene::kSceneLocalTransformField,
                        },
                    .Value = {.Type = scene::kSceneAffineType, .Data = matrix->dump()},
                },
        }},
    });
}

pg::Status SceneDocumentSession::RetirePrevious()
{
    if (Retiring)
    {
        engine::HostOperationReport report;
        if (const auto retired = Retiring->Play.ClosePreview(report); !retired)
        {
            return retired;
        }
        Retiring.reset();
    }
    return {};
}

pg::Status SceneDocumentSession::Close()
{
    if (const auto retired = RetirePrevious(); !retired)
    {
        return retired;
    }
    Retiring = std::move(Current);
    SelectedObject.reset();
    return RetirePrevious();
}

scene::AssetId SceneDocumentSession::Root() const noexcept { return Current ? Current->Root : scene::AssetId{}; }
std::string_view SceneDocumentSession::Key() const noexcept
{
    if (!Current)
    {
        return {};
    }
    const auto& documents = Current->Workspace.Documents;
    const auto entry = documents.find(Current->Root);
    return entry != documents.end() && entry->second.Origin ? entry->second.Origin->Key : Current->Key;
}
SceneWorkspace* SceneDocumentSession::Workspace() noexcept { return Current ? &Current->Workspace : nullptr; }
ScenePlaySession* SceneDocumentSession::Play() noexcept { return Current ? &Current->Play : nullptr; }
const std::optional<scene::ObjectKey>& SceneDocumentSession::Selection() const noexcept { return SelectedObject; }
void SceneDocumentSession::Select(std::optional<scene::ObjectKey> selection) { SelectedObject = std::move(selection); }
} // namespace pg::editor
