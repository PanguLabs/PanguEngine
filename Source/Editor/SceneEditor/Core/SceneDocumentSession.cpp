#include "SceneDocumentSession.h"

#include "EditorAssetIndex.h"
#include "ScenePlaySession.h"
#include "SceneWorkspace.h"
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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace pg::editor
{
namespace
{
using Position = std::array<double, 3>;
using Json = nlohmann::json;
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
    std::filesystem::path Source;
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
    if (const auto normalized = asset::NormalizeAssetPath(std::string{key}, ".scene.json"); Current && normalized)
    {
        const auto utf8 = normalized->generic_u8string();
        if (Current->Key == std::string{utf8.begin(), utf8.end()})
        {
            if (const auto conflict = CurrentIdentityConflict())
            {
                return {.AssetFailure = *conflict};
            }
            return {.State = EditorOpenState::kFocused};
        }
    }
    if (Current && Current->Play.HasPlay())
    {
        return {.State = EditorOpenState::kStopPlay};
    }
    if (Retiring)
    {
        return {.State = EditorOpenState::kRetiring};
    }
    if (Current && Current->Workspace.IsDirty(Current->Root))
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

    const auto assetRoot = EditorAssetIndex::ResolveProjectAssets(ProjectRoot);
    if (!assetRoot)
    {
        return {.AssetFailure = assetRoot.error()};
    }
    const auto root = Assets.FindScene(key);
    if (!root)
    {
        return {.AssetFailure = root.error()};
    }
    const auto entries = Assets.Entries();
    const auto selected = std::ranges::find(entries, *root, &AssetEntry::Id);
    auto candidate = std::make_unique<Document>(*root, selected->Key, Schema);
    std::set<scene::AssetId> conflicts;
    for (const auto& issue : Assets.Issues())
    {
        if (issue.Reason == AssetIssueReason::kDuplicateIdentity)
        {
            conflicts.insert(issue.Id);
        }
    }
    for (const auto& entry : entries)
    {
        if (!entry.Exists || !entry.Id.IsValid() || conflicts.contains(entry.Id) ||
            (entry.Kind != AssetKind::kScene && entry.Kind != AssetKind::kPrefab))
        {
            continue;
        }
        const auto path = EditorAssetIndex::ResolveDocumentPath(*assetRoot, entry.Key);
        if (!path)
        {
            if (entry.Id == *root)
            {
                return {.AssetFailure = path.error()};
            }
            continue;
        }
        const auto kind = entry.Kind == AssetKind::kScene ? scene::DocumentKind::kScene : scene::DocumentKind::kPrefab;
        const auto registered = candidate->Workspace.Register(entry.Id, *path, kind);
        if (entry.Id == *root)
        {
            const auto document = registered ? candidate->Workspace.Open(*root, *path) : registered;
            if (!document)
            {
                return {.EditFailure = document.error()};
            }
            candidate->Source = *path;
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
    SelectedObject.reset();
    return {.State = EditorOpenState::kOpened};
}

std::optional<AssetIssue> SceneDocumentSession::CurrentIdentityConflict() const
{
    if (!Current)
    {
        return std::nullopt;
    }
    const auto issues = Assets.Issues();
    const auto conflict = std::ranges::find_if(
        issues, [this](const AssetIssue& issue)
        { return issue.Reason == AssetIssueReason::kDuplicateIdentity && issue.Id == Current->Root; });
    return conflict == issues.end() ? std::nullopt : std::optional{*conflict};
}

std::expected<void, EditorSaveError> SceneDocumentSession::Save()
{
    if (!Current)
    {
        return std::unexpected(
            EditError{.Reason = EditErrorReason::kNotOpen, .Document = {}, .Content = {}, .Collision = {}});
    }
    const auto root = EditorAssetIndex::ResolveProjectAssets(ProjectRoot);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    const auto source = EditorAssetIndex::ResolveDocumentPath(*root, Current->Key);
    if (!source)
    {
        return std::unexpected(source.error());
    }
    if (*source != Current->Source)
    {
        return std::unexpected(EditError{
            .Reason = EditErrorReason::kVersionChanged, .Document = Current->Root, .Content = {}, .Collision = {}});
    }
    if (const auto saved = Current->Workspace.Save(Current->Root); !saved)
    {
        return std::unexpected(saved.error());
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
std::string_view SceneDocumentSession::Key() const noexcept { return Current ? Current->Key : std::string_view{}; }
SceneWorkspace* SceneDocumentSession::Workspace() noexcept { return Current ? &Current->Workspace : nullptr; }
ScenePlaySession* SceneDocumentSession::Play() noexcept { return Current ? &Current->Play : nullptr; }
const std::optional<scene::ObjectKey>& SceneDocumentSession::Selection() const noexcept { return SelectedObject; }
void SceneDocumentSession::Select(std::optional<scene::ObjectKey> selection) { SelectedObject = std::move(selection); }
} // namespace pg::editor
