#include <ScenePlaySession.h>

#include <SceneWorkspace.h>

#include <Check.h>
#include <EcsError.h>
#include <EngineHost.h>
#include <Error.h>
#include <HostOperation.h>
#include <ModuleError.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneWorldPreparation.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <algorithm>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace scene;

[[nodiscard]] constexpr auto InvalidState() noexcept
{
    return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
}

[[nodiscard]] pg::Status Fail(SceneReport& report, Error error) noexcept
{
    report.Failure = error;
    return std::unexpected(error);
}

struct OwnedScope
{
    module::ScopeHandle Handle;
    bool Closing{};

    [[nodiscard]] pg::Status Close(engine::EngineHost& host, engine::HostOperationReport& report) noexcept
    {
        if (!Handle.IsValid())
        {
            return {};
        }
        auto status = Closing ? pg::Status{} : host.BeginCloseScope(Handle, report);
        if (status)
        {
            Closing = true;
            status = host.TryFinishCloseScope(Handle, report);
        }
        if (!status && status.error() != module::MakeModuleError(module::ModuleError::kScopeNotFound))
        {
            return status;
        }
        *this = {};
        return {};
    }
};

struct SessionWorld
{
    OwnedScope Context;
    OwnedScope Scope;
    module::ScopeAccess<ecs::World> Access;
    std::vector<InstanceBinding> Instances;

    [[nodiscard]] pg::Status Open(engine::EngineHost& host, engine::HostOperationReport& report) noexcept
    {
        const auto context = host.CreateContext(report);
        if (!context)
        {
            return std::unexpected(context.error());
        }
        Context.Handle = *context;
        const auto world = host.CreateWorld(*context, report);
        if (!world)
        {
            return std::unexpected(world.error());
        }
        Scope.Handle = *world;
        const auto access = ecs::AcquireWorld(host, *world);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        Access = *access;
        return {};
    }

    [[nodiscard]] pg::Status Close(engine::EngineHost& host, engine::HostOperationReport& report) noexcept
    {
        Access = {};
        Instances.clear();
        const auto world = Scope.Close(host, report);
        return world ? Context.Close(host, report) : world;
    }

    [[nodiscard]] Result<EntityRef> Find(const ResolvedTarget& target) const noexcept
    {
        const auto borrow = Access.TryBorrow();
        if (!borrow)
        {
            return std::unexpected(borrow.error());
        }
        const auto instance = std::ranges::find(Instances, target.Instance, &InstanceBinding::Placement);
        if (instance == Instances.end())
        {
            return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance));
        }
        return (*borrow)->Scenes().Find(instance->Instance, target.Object);
    }
};

[[nodiscard]] bool OmitComponentPart(InstanceRecipe& recipe, const ContentIssue& issue)
{
    if (!issue.Node.IsValid())
    {
        if (recipe.Anchor && issue.Reason == ContentIssueReason::kUnresolvedReference)
        {
            recipe.Anchor.reset();
            return true;
        }
        return false;
    }
    if (!issue.Component.IsValid() || issue.Placements.size() < recipe.Placement.size())
    {
        return false;
    }
    const auto node = std::ranges::find_if(recipe.Nodes,
                                           [&](const NodeRecipe& candidate)
                                           {
                                               return candidate.Key.Node == issue.Node &&
                                                      std::ranges::equal(
                                                          candidate.Key.Placements,
                                                          std::span{issue.Placements}.subspan(recipe.Placement.size()));
                                           });
    if (node == recipe.Nodes.end())
    {
        return false;
    }
    const auto component = std::ranges::find(node->Components, issue.Component, &ComponentRecipe::Id);
    if (component == node->Components.end())
    {
        return false;
    }
    if ((issue.Reason == ContentIssueReason::kUnresolvedReference ||
         issue.Reason == ContentIssueReason::kReferenceTypeMismatch) &&
        std::erase_if(component->Fields, [&](const FieldRecipe& field) { return field.Id == issue.Field; }) != 0)
    {
        return true;
    }
    node->Components.erase(component);
    return true;
}

void AppendIssues(SceneReport& report, const std::vector<ContentIssue>& issues)
{
    for (const auto& issue : issues)
    {
        if (!std::ranges::contains(report.Issues, issue))
        {
            report.Issues.push_back(issue);
        }
    }
}

[[nodiscard]] Result<SceneInstanceId>
UpdatePreviewInstance(SceneGraph& graph, LoadScene& input, std::optional<SceneInstanceId> previous, SceneReport& report)
{
    for (;;)
    {
        SceneCommand command =
            previous ? SceneCommand{UpdateScene{.Instance = *previous, .Content = input}} : SceneCommand{input};
        const auto result = graph.CommitAtSafePoint(std::move(command));
        if (!result)
        {
            return std::unexpected(result.error());
        }
        AppendIssues(report, result->Report.Issues);
        if (result->Kind == OutcomeKind::kSucceeded && previous)
        {
            return *previous;
        }
        if (result->Kind == OutcomeKind::kSucceeded && result->Instance)
        {
            return *result->Instance;
        }
        const auto cause = result->Report.Failure.value_or(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
        const bool geometry = cause == ecs::MakeEcsError(ecs::EcsError::kSceneTransformCycle) ||
                              cause == ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform) ||
                              cause == ecs::MakeEcsError(ecs::EcsError::kScenePoseUnrepresentable);
        // 有具体字段或组件时继续更新同一实例中的其余节点。
        if (geometry || std::ranges::none_of(result->Report.Issues, [&](const ContentIssue& issue)
                                             { return OmitComponentPart(input.Recipe, issue); }))
        {
            report.Request = result->Request;
            report.Instance = result->Report.Instance;
            report.Placements = result->Report.Placements;
            report.Node = result->Report.Node;
            report.Target = result->Report.Target;
            return std::unexpected(cause);
        }
    }
}

[[nodiscard]] pg::Status ReconcilePreview(SceneGraph& graph, SessionWorld& world, const SceneRecipe& recipe,
                                          SceneReport& report, std::span<const SceneExternalBindings> externals)
{
    // 先处理新版本仍拥有的实例，让存活根的空间参照可更新，再退休已删除实例。
    std::vector<InstanceBinding> current;
    current.reserve(recipe.Instances.size());
    std::vector<InstanceRecipe> applied;
    auto previous = world.Instances;
    std::optional<Error> firstFailure;
    for (const auto& instance : recipe.Instances)
    {
        const auto old = std::ranges::find(previous, instance.Placement, &InstanceBinding::Placement);
        const auto existing = old == previous.end() ? std::nullopt : std::optional{old->Instance};
        const auto bindings = std::ranges::find(externals, instance.Placement, &SceneExternalBindings::Placement);
        LoadScene input{
            .Recipe = instance,
            .Bindings = bindings == externals.end() ? std::vector<ExternalBinding>{} : bindings->Bindings,
            .Instances = current,
            .Editable = true,
        };
        auto updated = UpdatePreviewInstance(graph, input, existing, report);
        if (!updated)
        {
            firstFailure = firstFailure.value_or(updated.error());
        }
        if (updated || existing)
        {
            current.push_back({.Placement = instance.Placement, .Instance = updated ? *updated : *existing});
        }
        if (updated)
        {
            applied.push_back(std::move(input.Recipe));
        }
        if (old != previous.end())
        {
            previous.erase(old);
        }
    }
    SceneReport bindings;
    if (const auto bound = BindSceneRecipeReferences(graph, applied, current, bindings, externals); !bound)
    {
        AppendIssues(report, bindings.Issues);
        if (!firstFailure)
        {
            firstFailure = bound.error();
            report.Request = bindings.Request;
            report.Instance = bindings.Instance;
            report.Placements = std::move(bindings.Placements);
            report.BindingTarget = bindings.BindingTarget;
        }
    }
    for (const auto& stale : previous)
    {
        const auto retired = graph.CommitAtSafePoint(Unload{.Instance = stale.Instance});
        if (!retired || retired->Kind != OutcomeKind::kSucceeded)
        {
            firstFailure = firstFailure.value_or(
                retired ? retired->Report.Failure.value_or(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneInstance))
                        : retired.error());
            current.push_back(stale);
        }
    }
    world.Instances = std::move(current);
    return firstFailure ? Fail(report, *firstFailure) : pg::Status{};
}
} // namespace

struct ScenePlaySession::State
{
    engine::EngineHost* Host{};
    SceneWorkspace* Workspace{};
    scene::AssetId Root;
    module::ModuleId Project;
    SessionWorld Preview;
    SessionWorld Play;
    scene::SceneReport LastPreview;
    std::uint64_t PreviewVersion{};
    std::optional<scene::AssetId> Pending;
    std::optional<scene::SceneRecipe> Prepared;
    std::uint64_t Revision{};
    bool Refreshing{};
};

ScenePlaySession::ScenePlaySession()
    : Data(std::make_unique<State>())
{
}

ScenePlaySession::~ScenePlaySession()
{
    PG_CHECK(!Data->Refreshing, "不能在刷新预览期间销毁会话");
    engine::HostOperationReport report;
    // 析构无法向调用方返回 Busy，宿主仍持有待排空的 Scope。
    [[maybe_unused]] const auto closed = ClosePreview(report);
}

pg::Status ScenePlaySession::OpenPreview(engine::EngineHost& host, SceneWorkspace& workspace, scene::AssetId root,
                                         scene::SceneReport& report, module::ModuleId project)
{
    report = {};
    report.Asset = root;
    if (Data->Host != nullptr || !root.IsValid())
    {
        return Fail(report, InvalidState().error());
    }
    Data->Host = &host;
    Data->Root = root;
    Data->Project = project;
    engine::HostOperationReport hostReport;
    if (const auto opened = Data->Preview.Open(host, hostReport); !opened)
    {
        report.World = Data->Preview.Scope.Handle;
        if (const auto closed = ClosePreview(hostReport); !closed)
        {
            report.CleanupFailure = closed.error();
        }
        return Fail(report, opened.error());
    }
    report.World = Data->Preview.Scope.Handle;
    const auto prepared = PrepareSceneWorld(host, project, report.World);
    if (prepared)
    {
        Data->Workspace = &workspace;
        workspace.Previews.push_back(this);
    }
    const auto refreshed = prepared ? RefreshPreview(report) : Fail(report, prepared.error());
    if (!refreshed)
    {
        if (const auto closed = ClosePreview(hostReport); !closed)
        {
            report.CleanupFailure = closed.error();
        }
        return refreshed;
    }
    return {};
}

pg::Status ScenePlaySession::RefreshPreview(scene::SceneReport& report)
{
    report = {};
    report.World = Data->Preview.Scope.Handle;
    report.Asset = Data->Root;
    if (Data->Workspace == nullptr || Data->Refreshing)
    {
        return Fail(report, InvalidState().error());
    }
    const auto edit = Data->Preview.Access.TryBorrow();
    if (!edit)
    {
        return Fail(report, edit.error());
    }
    Data->Refreshing = true;
    auto composition = Data->Workspace->Preview(Data->Root);
    report.Issues = std::move(composition.Issues);
    // 作者根无法投影时保留最后一次可用的实例，不能将失败解释为删除全部节点。
    if (Data->Workspace->AuthorIndex != nullptr && composition.Recipe.Instances.empty() && !report.Issues.empty())
    {
        Data->LastPreview = report;
        Data->Refreshing = false;
        ++Data->PreviewVersion;
        return {};
    }
    const auto bindings = ResolveSceneBindings(*Data->Host, Data->Project, report.World, composition.Recipe);
    const auto updated = bindings
                             ? ReconcilePreview((*edit)->Scenes(), Data->Preview, composition.Recipe, report, *bindings)
                             : Fail(report, bindings.error());
    Data->LastPreview = report;
    Data->Refreshing = false;
    ++Data->PreviewVersion;
    return updated;
}

void ScenePlaySession::WorkspaceChanged()
{
    scene::SceneReport report;
    const auto version = Data->PreviewVersion;
    if (const auto result = RefreshPreview(report); !result)
    {
        Data->LastPreview = std::move(report);
        Data->PreviewVersion = version + 1;
    }
}

pg::Status ScenePlaySession::ClosePreview(engine::HostOperationReport& report)
{
    if (Data->Host == nullptr)
    {
        return {};
    }
    if (Data->Refreshing)
    {
        return InvalidState();
    }
    if (auto* workspace = std::exchange(Data->Workspace, nullptr))
    {
        std::erase(workspace->Previews, this);
    }
    if (const auto play = StopPlay(report); !play)
    {
        return play;
    }
    const auto preview = Data->Preview.Close(*Data->Host, report);
    if (preview)
    {
        Data->Host = nullptr;
    }
    return preview;
}

pg::Status ScenePlaySession::RequestPlay()
{
    if (Data->Workspace == nullptr || Data->Pending || Data->Play.Context.Handle.IsValid())
    {
        return InvalidState();
    }
    Data->Pending = Data->Root;
    return {};
}

SceneWorkspace* ScenePlaySession::Workspace() const noexcept { return Data->Workspace; }
scene::AssetId ScenePlaySession::Root() const noexcept { return Data->Root; }
const EditorAssetIndex* ScenePlaySession::AuthorIndex() const noexcept
{
    return Data->Workspace != nullptr ? Data->Workspace->AuthorIndex : nullptr;
}

pg::Status ScenePlaySession::RequestPlay(scene::SceneRecipe recipe, std::uint64_t revision)
{
    if (Data->Workspace == nullptr || Data->Workspace->Revision() != revision || recipe.Instances.empty() ||
        !std::ranges::any_of(recipe.Instances, [&](const auto& instance)
                             { return instance.Placement.empty() && instance.Asset == Data->Root; }))
    {
        return InvalidState();
    }
    if (auto pending = RequestPlay(); !pending)
    {
        return pending;
    }
    Data->Prepared = std::move(recipe);
    Data->Revision = revision;
    return {};
}

pg::Status ScenePlaySession::PumpPlay(scene::SceneReport& report)
{
    report = {};
    if (Data->Workspace == nullptr || !Data->Pending)
    {
        return Fail(report, InvalidState().error());
    }
    const auto root = *Data->Pending;
    Data->Pending.reset();
    report.Asset = root;
    auto prepared = std::exchange(Data->Prepared, std::nullopt);
    if (prepared && Data->Revision != Data->Workspace->Revision())
    {
        return Fail(report, InvalidState().error());
    }
    scene::Composition composition;
    if (prepared)
    {
        composition.Recipe = std::move(*prepared);
    }
    else
    {
        composition = Data->Workspace->Preview(root);
    }
    if (!composition.Issues.empty() || composition.Recipe.Instances.empty())
    {
        report.Issues = composition.Issues;
        return Fail(report, ecs::MakeEcsError(ecs::EcsError::kInvalidSceneRecipe));
    }

    engine::HostOperationReport hostReport;
    const auto opened = Data->Play.Open(*Data->Host, hostReport);
    report.World = Data->Play.Scope.Handle;
    const auto load = [&] -> pg::Status
    {
        if (!opened)
        {
            return opened;
        }
        if (const auto prepared = PrepareSceneWorld(*Data->Host, Data->Project, report.World); !prepared)
        {
            return prepared;
        }
        const auto bindings = ResolveSceneBindings(*Data->Host, Data->Project, report.World, composition.Recipe);
        if (!bindings)
        {
            return std::unexpected(bindings.error());
        }
        const auto play = Data->Play.Access.TryBorrow();
        if (!play)
        {
            return std::unexpected(play.error());
        }
        return scene::LoadSceneRecipe((*play)->Scenes(), composition.Recipe, Data->Play.Instances, report, *bindings);
    };
    if (const auto loaded = load(); !loaded)
    {
        if (!report.World.IsValid())
        {
            report.World = Data->Play.Scope.Handle;
        }
        if (!report.Asset.IsValid())
        {
            report.Asset = root;
        }
        if (const auto closed = StopPlay(hostReport); !closed)
        {
            report.CleanupFailure = closed.error();
        }
        return Fail(report, loaded.error());
    }
    return {};
}

pg::Status ScenePlaySession::StopPlay(engine::HostOperationReport& report)
{
    Data->Pending.reset();
    Data->Prepared.reset();
    return Data->Host == nullptr ? pg::Status{} : Data->Play.Close(*Data->Host, report);
}

const scene::SceneReport& ScenePlaySession::PreviewReport() const noexcept { return Data->LastPreview; }
std::uint64_t ScenePlaySession::PreviewRevision() const noexcept { return Data->PreviewVersion; }
bool ScenePlaySession::HasPlay() const noexcept { return Data->Pending || Data->Play.Context.Handle.IsValid(); }
module::ScopeAccess<ecs::World> ScenePlaySession::PreviewWorld() const noexcept { return Data->Preview.Access; }
module::ScopeAccess<ecs::World> ScenePlaySession::PlayWorld() const noexcept { return Data->Play.Access; }
Result<scene::EntityRef> ScenePlaySession::FindPreview(const scene::ResolvedTarget& target) const noexcept
{
    return Data->Preview.Find(target);
}
Result<scene::EntityRef> ScenePlaySession::FindPlay(const scene::ResolvedTarget& target) const noexcept
{
    return Data->Play.Find(target);
}
} // namespace pg::editor
