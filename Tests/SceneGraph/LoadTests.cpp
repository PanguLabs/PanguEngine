#include "../ECS/EcsHostFixture.h"

#include <EcsError.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleBuiltin.h>
#include <ModuleCodePin.h>
#include <ModuleManager.h>
#include <ModuleOperation.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <flecs.h>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace pg::scene
{
namespace
{
constexpr ObjectKey kFirst{.Placements = {}, .Node = {.Low = 1}};
constexpr ObjectKey kSecond{.Placements = {}, .Node = {.Low = 2}};
constexpr ObjectKey kThird{.Placements = {}, .Node = {.Low = 3}};
constexpr ObjectKey kFourth{.Placements = {}, .Node = {.Low = 4}};
constexpr AssetId kAsset{.Low = 1};
constexpr ComponentId kProbeComponent{.Low = 10};
constexpr ComponentId kUnavailableComponent{.Low = 11};
constexpr FieldId kOptionalProbeTarget{.Low = 3};
constexpr PlacementId kA{.Low = 10};
constexpr PlacementId kB{.Low = 20};
constexpr int kSentinelValue = 91;

struct Sentinel
{
    int Value;
};

struct Resource
{
    std::shared_ptr<int> Lease;
};

class PreparedResource final : public PreparedComponent
{
public:
    explicit PreparedResource(std::shared_ptr<int> lease, ecs_id_t sentinel = {}) noexcept
        : Lease(std::move(lease))
        , SentinelId(sentinel)
    {
    }

    [[nodiscard]] Status Validate(const SceneReadView& view, SceneReport& /*report*/) const noexcept override
    {
        if (SentinelId != 0)
        {
            const auto* value = static_cast<const Sentinel*>(view.ReadSingleton(SentinelId));
            if (value == nullptr || value->Value != kSentinelValue)
            {
                return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidSceneComponent));
            }
        }
        return {};
    }

    void Install(flecs::entity target, const PublishedEntities& /*entities*/) noexcept override
    {
        target.set(Resource{std::move(Lease)});
    }

private:
    std::shared_ptr<int> Lease;
    ecs_id_t SentinelId;
};

[[nodiscard]] NodeRecipe Node(const ObjectKey& key, std::vector<ComponentRecipe> components,
                              std::optional<ObjectKey> parent = {})
{
    return {
        .Key = key,
        .SourceAsset = kAsset,
        .Name = {},
        .Parent = std::move(parent),
        .Components = std::move(components),
    };
}

[[nodiscard]] LoadScene LoadNodes(std::vector<NodeRecipe> nodes, std::vector<PlacementId> placement = {})
{
    return {
        .Recipe = {.Placement = std::move(placement), .Asset = kAsset, .Anchor = {}, .Nodes = std::move(nodes)},
        .Bindings = {},
        .Instances = {},
    };
}

[[nodiscard]] ComponentRecipe Ref(FieldId field, ReferenceRecipe reference)
{
    reference.Required = field == kSceneRequiredReferenceField;
    reference.TargetComponent = kSceneSpatialComponent;
    return {
        .Id = kSceneReferenceComponent,
        .Fields = {{.Id = field, .Type = kSceneEntityReferenceType, .Data = std::move(reference)}},
    };
}

[[nodiscard]] std::set<ecs_entity_t> Visible(const flecs::world& native)
{
    std::set<ecs_entity_t> visible;
    native.each(EcsWildcard, [&](flecs::entity entity) { visible.insert(entity.id()); });
    return visible;
}

// NOLINTBEGIN(bugprone-unchecked-optional-access) ASSERT_TRUE 中止测试，之后才读取已验证的结果。
TEST(Load, NoPartialVisibility)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto& native = (*borrow)->Native();
    const auto sentinel = native.component<Sentinel>().id();
    native.component<Resource>();
    native.component<SceneRenderable>();
    native.set(Sentinel{kSentinelValue});
    const auto resource = std::make_shared<int>(0);
    std::size_t calls{};
    std::size_t nativeNotifications{};
    const auto observer = native.observer<const Resource>().event(EcsOnSet).each([&](const Resource&) noexcept
                                                                                 { ++nativeNotifications; });
    bool fail = true;
    ASSERT_TRUE(graph.RegisterComponent(
        kProbeComponent,
        SceneComponentAdapter{{},
                              native.id<Resource>(),
                              [&](const ComponentRecipe&, const SceneReadView& view,
                                  SceneReport&) noexcept -> Result<std::unique_ptr<PreparedComponent>>
                              {
                                  const auto* published = static_cast<const Sentinel*>(view.ReadSingleton(sentinel));
                                  EXPECT_NE(published, nullptr);
                                  if (published != nullptr)
                                  {
                                      EXPECT_EQ(published->Value, kSentinelValue);
                                  }
                                  EXPECT_EQ(nativeNotifications, 0U);
                                  ++calls;
                                  if (fail && calls == 2)
                                  {
                                      EXPECT_EQ(resource.use_count(), 2);
                                      return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kInvalidDeltaTime));
                                  }
                                  return std::make_unique<PreparedResource>(resource, sentinel);
                              }}));
    const auto visibleBefore = Visible(native);
    const auto aliveBefore = ecs_get_entities(native.c_ptr()).alive_count;
    const auto resourcesBefore = resource.use_count();
    std::size_t addedNotifications{};
    SceneInstanceId installed{};
    const auto success = graph.Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept
        {
            if (change.Kind != SceneChangeKind::kAdded)
            {
                return;
            }
            ++addedNotifications;
            installed = change.Instance;
            const auto first = graph.Find(change.Instance, kFirst);
            const auto second = graph.Find(change.Instance, kSecond);
            ASSERT_TRUE(first);
            ASSERT_TRUE(second);
            const auto firstEntity = graph.Resolve(*first);
            const auto secondEntity = graph.Resolve(*second);
            ASSERT_TRUE(firstEntity);
            ASSERT_TRUE(secondEntity);
            EXPECT_EQ(change.Entities.size(), 3U);
            EXPECT_EQ(secondEntity->target(EcsChildOf).id(), firstEntity->id());
            const auto* value = firstEntity->try_get<SceneRenderable>();
            ASSERT_NE(value, nullptr);
            EXPECT_EQ(value->Mesh.Value, "test.mesh");
            EXPECT_EQ(native.query<const Resource>().count(), 2);
            std::set<ecs_entity_t> targets;
            native.each([&](flecs::entity entity, const Resource&) { targets.insert(entity.id()); });
            const std::set expected{firstEntity->id(), secondEntity->id()};
            EXPECT_EQ(targets, expected);
            EXPECT_EQ(nativeNotifications, 2U);
        },
    });
    ASSERT_TRUE(success);
    const ComponentRecipe probe{.Id = kProbeComponent, .Fields = {}};
    const ComponentRecipe renderable{
        .Id = kSceneRenderableComponent,
        .Fields =
            {
                {.Id = kSceneMeshField, .Type = kSceneResourceKeyType, .Data = ResourceKey{.Value = "test.mesh"}},
                {
                    .Id = kSceneMaterialField,
                    .Type = kSceneResourceKeyType,
                    .Data = ResourceKey{.Value = "test.mat"},
                },
            },
    };
    const auto command = LoadNodes({Node(kFirst, {probe, renderable}), Node(kSecond, {probe}, kFirst)});
    const auto rejected = graph.Submit(command);
    ASSERT_TRUE(rejected);
    EXPECT_EQ(Visible(native), visibleBefore);
    EXPECT_EQ(ecs_get_entities(native.c_ptr()).alive_count, aliveBefore);
    EXPECT_FALSE(rejected->Poll());
    ASSERT_TRUE(graph.Flush());
    const auto failure = rejected->Poll();
    ASSERT_TRUE(failure);
    EXPECT_EQ(failure->Kind, OutcomeKind::kFailed);
    ASSERT_EQ(failure->Report.Issues.size(), 1U);
    EXPECT_EQ(failure->Report.Issues.front().Node, kSecond.Node);
    EXPECT_EQ(failure->Report.Issues.front().Component, kProbeComponent);
    EXPECT_EQ(Visible(native), visibleBefore);
    EXPECT_EQ(ecs_get_entities(native.c_ptr()).alive_count, aliveBefore);
    EXPECT_EQ(resource.use_count(), resourcesBefore);
    EXPECT_EQ(native.get<Sentinel>().Value, kSentinelValue);
    EXPECT_EQ(addedNotifications, 0U);
    EXPECT_EQ(nativeNotifications, 0U);

    fail = false;
    const auto unavailable = graph.Submit(command);
    ASSERT_TRUE(unavailable);
    EXPECT_EQ(resource.use_count(), resourcesBefore + 2);
    native.set(Sentinel{0});
    ASSERT_TRUE(graph.Flush());
    const auto invalid = unavailable->Poll();
    ASSERT_TRUE(invalid);
    EXPECT_EQ(invalid->Kind, OutcomeKind::kFailed);
    EXPECT_EQ(resource.use_count(), resourcesBefore);
    EXPECT_EQ(addedNotifications, 0U);
    EXPECT_EQ(nativeNotifications, 0U);
    EXPECT_EQ(Visible(native), visibleBefore);
    native.set(Sentinel{kSentinelValue});
    const auto retry = graph.Submit(command);
    ASSERT_TRUE(retry);
    EXPECT_EQ(Visible(native), visibleBefore);
    ASSERT_TRUE(graph.Flush());
    ASSERT_TRUE(retry->Poll());
    EXPECT_EQ(retry->Poll()->Instance, installed);
    EXPECT_EQ(addedNotifications, 1U);
    EXPECT_EQ(resource.use_count(), resourcesBefore + 2);
    EXPECT_EQ(ecs_get_entities(native.c_ptr()).alive_count, aliveBefore + 3);
    ASSERT_TRUE(graph.Submit(Unload{.Instance = installed}));
    ASSERT_TRUE(graph.Flush());
    EXPECT_EQ(resource.use_count(), resourcesBefore);
    EXPECT_EQ(Visible(native), visibleBefore);
    observer.destruct();
}

TEST(Load, Bindings)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    const auto other = host.CreateWorld(*context, report);
    ASSERT_TRUE(other);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto& native = (*borrow)->Native();
    native.component<SceneReferences>();
    const auto spatialNative = native.component<SceneSpatial>().id();
    const auto added = [&](LoadScene command) -> std::optional<SceneInstanceId>
    {
        const auto queued = graph.Submit(std::move(command));
        if (!queued || !graph.Flush())
        {
            return std::nullopt;
        }
        const auto result = queued->Poll();
        return result ? result->Instance : std::nullopt;
    };
    const ComponentRecipe spatial{.Id = kSceneSpatialComponent, .Fields = {}};
    const auto makeTarget = [&](PlacementId placement)
    { return LoadNodes({Node(kFirst, {spatial}), Node(kSecond, {})}, {placement}); };
    const auto a = added(makeTarget(kA));
    const auto b = added(makeTarget(kB));
    const auto nextA = added(makeTarget(kA));
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    ASSERT_TRUE(nextA);
    const auto aFirst = graph.Find(*a, kFirst);
    const auto bFirst = graph.Find(*b, kFirst);
    const auto nextAFirst = graph.Find(*nextA, kFirst);
    ASSERT_TRUE(aFirst);
    ASSERT_TRUE(bFirst);
    ASSERT_TRUE(nextAFirst);
    EXPECT_NE(*aFirst, *bFirst);
    EXPECT_NE(*aFirst, *nextAFirst);

    const auto staticReference =
        Ref(kSceneRequiredReferenceField, {
                                              .Required = false,
                                              .Target = ResolvedTarget{.Instance = {kA}, .Object = kFirst},
                                              .ExternalBinding = {},
                                              .TargetComponent = {},
                                          });
    auto placed = LoadNodes({Node(kFirst, {staticReference})});
    EXPECT_FALSE(added(placed));
    placed.Instances = {{.Placement = {kA}, .Instance = *b}};
    EXPECT_FALSE(added(placed));
    placed.Instances = {{.Placement = {kA}, .Instance = *nextA}};
    const auto bound = added(placed);
    ASSERT_TRUE(bound);
    const auto placedKey = graph.Find(*bound, kFirst);
    ASSERT_TRUE(placedKey);
    const auto placedEntity = graph.Resolve(*placedKey);
    ASSERT_TRUE(placedEntity);
    EXPECT_EQ(placedEntity->get<SceneReferences>().Required, *nextAFirst);
    auto anchored = LoadNodes({Node(kFirst, {spatial})}, {kB});
    anchored.Recipe.Anchor = ResolvedTarget{.Instance = {kA}, .Object = kFirst};
    anchored.Instances = placed.Instances;
    const auto anchoredInstance = added(anchored);
    ASSERT_TRUE(anchoredInstance);
    const auto anchoredNode = graph.Find(*anchoredInstance, kFirst);
    ASSERT_TRUE(anchoredNode);
    const auto anchoredEntity = graph.Resolve(*anchoredNode);
    ASSERT_TRUE(anchoredEntity);
    EXPECT_EQ(anchoredEntity->target(EcsChildOf).get<SceneSpatial>().Origin, *nextAFirst);

    const auto local = [&](const ObjectKey& key)
    {
        return Ref(kSceneRequiredReferenceField, {
                                                     .Required = false,
                                                     .Target = ResolvedTarget{.Instance = {}, .Object = key},
                                                     .ExternalBinding = {},
                                                     .TargetComponent = {},
                                                 });
    };
    const auto linked =
        added(LoadNodes({Node(kFirst, {spatial, local(kSecond)}), Node(kSecond, {spatial, local(kFirst)})}));
    ASSERT_TRUE(linked);
    const auto first = graph.Find(*linked, kFirst);
    const auto second = graph.Find(*linked, kSecond);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    const auto firstEntity = graph.Resolve(*first);
    const auto secondEntity = graph.Resolve(*second);
    ASSERT_TRUE(firstEntity);
    ASSERT_TRUE(secondEntity);
    EXPECT_EQ(firstEntity->get<SceneReferences>().Required, *second);
    EXPECT_EQ(secondEntity->get<SceneReferences>().Required, *first);

    const auto external = [&](FieldId field)
    {
        return LoadNodes({
            Node(kFirst,
                 {Ref(field, {.Required = false, .Target = {}, .ExternalBinding = "target", .TargetComponent = {}})}),
        });
    };
    EXPECT_TRUE(added(external(kSceneNullableReferenceField)));
    EXPECT_FALSE(added(external(kSceneRequiredReferenceField)));
    for (const auto field : {kSceneNullableReferenceField, kSceneRequiredReferenceField})
    {
        auto command = external(field);
        command.Bindings = {{.Name = "target", .Instance = *a, .Object = kFirst}};
        EXPECT_TRUE(added(command));
        command.Bindings.front().Object = kSecond;
        EXPECT_FALSE(added(command));
        command.Bindings.front().Object = kFirst;
        command.Bindings.front().Instance.World = *other;
        EXPECT_FALSE(added(command));
    }

    native.component<Resource>();
    const auto pendingResource = std::make_shared<int>(0);
    std::size_t prepares{};
    constexpr FieldDescription kProbeTargetSchema{
        .Type = kSceneEntityReferenceType,
        .Kind = FieldKind::kNullableReference,
        .TargetComponent = kUnavailableComponent,
    };
    ASSERT_TRUE(graph.RegisterComponent(
        kProbeComponent, SceneComponentAdapter{{{kOptionalProbeTarget, kProbeTargetSchema}},
                                               native.id<Resource>(),
                                               [&](const ComponentRecipe&, const SceneReadView& view,
                                                   SceneReport&) noexcept -> Result<std::unique_ptr<PreparedComponent>>
                                               {
                                                   if (prepares == 0)
                                                   {
                                                       EXPECT_NE(view.Read(*aFirst, spatialNative), nullptr);
                                                   }
                                                   ++prepares;
                                                   return std::make_unique<PreparedResource>(pendingResource);
                                               }}));
    const auto retired = graph.Submit(Unload{.Instance = *a});
    const auto replacement = graph.Submit(makeTarget(kA));
    auto stale = external(kSceneNullableReferenceField);
    stale.Bindings = {{.Name = "target", .Instance = *a, .Object = kFirst}};
    stale.Recipe.Nodes.front().Components.push_back({.Id = kProbeComponent, .Fields = {}});
    const auto rejected = graph.Submit(stale);
    ASSERT_TRUE(retired);
    ASSERT_TRUE(replacement);
    ASSERT_TRUE(rejected);
    EXPECT_TRUE(graph.Resolve(*aFirst));
    EXPECT_EQ(prepares, 1U);
    EXPECT_EQ(pendingResource.use_count(), 2);
    ASSERT_TRUE(graph.Flush());
    const auto replacementResult = replacement->Poll();
    const auto failure = rejected->Poll();
    ASSERT_TRUE(replacementResult);
    ASSERT_TRUE(replacementResult->Instance);
    EXPECT_EQ(replacementResult->Instance->Slot, a->Slot);
    EXPECT_NE(replacementResult->Instance->Generation, a->Generation);
    ASSERT_TRUE(failure);
    EXPECT_EQ(failure->Kind, OutcomeKind::kFailed);
    ASSERT_EQ(failure->Report.Issues.size(), 1U);
    EXPECT_EQ(failure->Report.Issues.front().Field, kSceneNullableReferenceField);
    EXPECT_EQ(failure->Report.BindingTarget, *a);
    EXPECT_EQ(prepares, 1U);
    EXPECT_EQ(pendingResource.use_count(), 1);
    EXPECT_FALSE(graph.Resolve(*aFirst));
    EXPECT_FALSE(graph.Find(*a, kFirst));
    EXPECT_TRUE(graph.Resolve(*nextAFirst));

    const ReferenceRecipe optionalProbeTarget{
        .Required = false,
        .Target = {},
        .ExternalBinding = "probe",
        .TargetComponent = kUnavailableComponent,
    };
    const FieldRecipe probeField{
        .Id = kOptionalProbeTarget,
        .Type = kSceneEntityReferenceType,
        .Data = optionalProbeTarget,
    };
    const ComponentRecipe probeComponent{.Id = kProbeComponent, .Fields = {probeField}};
    auto probe = LoadNodes({Node(kFirst, {probeComponent})});
    EXPECT_TRUE(added(probe));
    probe.Bindings = {{.Name = "probe", .Instance = *nextA, .Object = kFirst}};
    EXPECT_FALSE(added(probe));
}

TEST(Load, RecycledNativeGenerationDoesNotReviveReferences)
{
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    auto* const native = (*borrow)->Native().c_ptr();
    std::vector<EntityRef> published;
    std::vector<EntityRef> retired;
    const auto listener = graph.Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept
        {
            if (change.Kind == SceneChangeKind::kAdded)
            {
                published = change.Entities;
            }
            else
            {
                retired = change.Entities;
            }
        },
    });
    ASSERT_TRUE(listener);
    const auto command = LoadNodes({Node(kFirst, {})});
    const auto original = graph.Submit(command);
    ASSERT_TRUE(original);
    ASSERT_TRUE(graph.Flush());
    const auto loaded = original->Poll();
    ASSERT_TRUE(loaded);
    ASSERT_TRUE(loaded->Instance);
    const auto previous = published;
    ASSERT_EQ(previous.size(), 2U);
    ASSERT_TRUE(graph.Submit(Unload{.Instance = *loaded->Instance}));
    ASSERT_TRUE(graph.Flush());
    EXPECT_EQ(retired, previous);

    for (const auto old : previous)
    {
        EXPECT_FALSE(graph.Resolve(old));
        // 保持槽已释放，模拟原生代次回绕到它上次发出的值。
        ecs_set_version(native, old.Entity);
        EXPECT_FALSE(ecs_is_alive(native, old.Entity));
    }

    ASSERT_TRUE(graph.Submit(command));
    ASSERT_TRUE(graph.Flush());
    ASSERT_EQ(published.size(), previous.size());
    for (const auto ref : previous)
    {
        const auto replacement = std::ranges::find(published, ref.Entity, &EntityRef::Entity);
        ASSERT_NE(replacement, published.end());
        EXPECT_NE(replacement->Serial, ref.Serial);
        EXPECT_TRUE(graph.Resolve(*replacement));
        EXPECT_FALSE(graph.Resolve(ref));
    }
}

TEST(Load, BuiltinSchemaMatchesRuntimeValidation)
{
    class Source final : public ContentSource
    {
    public:
        std::expected<SceneDocument, ContentIssue> Read(AssetId /*asset*/) override { return Document; }
        SceneDocument Document;
    } source;
    source.Document = {
        .Asset = kAsset,
        .Kind = DocumentKind::kScene,
        .Nodes =
            {
                {
                    .Id = kFirst.Node,
                    .Name = {},
                    .Parent = {},
                    .Components =
                        {
                            {
                                .Id = kSceneRenderableComponent,
                                .Fields =
                                    {
                                        {
                                            .Id = kSceneMeshField,
                                            .Value =
                                                {
                                                    .Type = kSceneResourceKeyType,
                                                    .Data = std::string{"\"test.mesh\""},
                                                },
                                        },
                                    },
                            },
                        },
                },
            },
        .Placements = {},
        .Overrides = {},
    };
    const auto composition = Compose(kAsset, source, BuiltinSceneSchema());
    ASSERT_EQ(composition.Issues.size(), 1U);
    EXPECT_EQ(composition.Issues.front().Reason, ContentIssueReason::kMissingField);
    EXPECT_EQ(composition.Issues.front().Field, kSceneMaterialField);
    ASSERT_EQ(composition.Recipe.Instances.size(), 1U);

    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    const auto queued = graph.Submit(LoadScene{.Recipe = composition.Recipe.Instances.front()});
    ASSERT_TRUE(queued);
    ASSERT_TRUE(graph.Flush());
    const auto result = queued->Poll();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->Kind, OutcomeKind::kFailed);
    EXPECT_EQ(result->Report.Issues, composition.Issues);
}

TEST(Load, ProviderPinnedUntilNativeWorldCleanup)
{
    module::RegistrationScope declarations;
    module::ModuleOperationReport providerReport;
    auto provider = module::ModuleManager::Create(declarations, module::BuiltinResidentQueries(), {}, providerReport);
    ASSERT_TRUE(provider);
    const auto handles = provider->Modules();
    for (const auto handle : handles)
    {
        ASSERT_TRUE(provider->Register(handle, providerReport));
        ASSERT_TRUE(provider->Activate(handle, providerReport));
    }
    auto code = provider->TryPinForBusiness(handles.back());
    ASSERT_TRUE(code);
    const auto resource = std::make_shared<int>(0);
    bool closeStarted{};
    bool cleanupRan{};
    int prepareCalls{};
    bool captureDestroyed{};
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    const auto& native = (*borrow)->Native();
    auto& graph = (*borrow)->Scenes();
    const auto component = native.component<Resource>();
    const auto releaseCapture = [&](int*) noexcept
    {
        captureDestroyed = true;
        if (closeStarted)
        {
            EXPECT_FALSE(provider->TryFinishShutdown(providerReport));
        }
    };
    auto prepareCapture = std::unique_ptr<int, decltype(releaseCapture)>(&prepareCalls, releaseCapture);
    ASSERT_TRUE(graph.RegisterComponent(
        kProbeComponent, SceneComponentAdapter{{},
                                               component.id(),
                                               [&, calls = std::move(prepareCapture)](
                                                   const ComponentRecipe&, const SceneReadView&,
                                                   SceneReport&) noexcept -> Result<std::unique_ptr<PreparedComponent>>
                                               {
                                                   ++*calls;
                                                   return std::make_unique<PreparedResource>(resource);
                                               },
                                               std::move(*code)}));
    // 场景外组件值在 SceneGraph 析构后由 flecs 清理。
    auto cleanup = std::shared_ptr<int>(resource.get(),
                                        [&, hold = resource](int* value) noexcept
                                        {
                                            EXPECT_EQ(value, hold.get());
                                            cleanupRan = true;
                                            if (closeStarted)
                                            {
                                                EXPECT_FALSE(provider->TryFinishShutdown(providerReport));
                                            }
                                        });
    native.entity().set(Resource{std::move(cleanup)});
    const auto waiting = graph.Submit(LoadNodes({Node(kFirst, {{.Id = kProbeComponent, .Fields = {}}})}));
    ASSERT_TRUE(waiting);
    EXPECT_EQ(prepareCalls, 1);
    EXPECT_FALSE(captureDestroyed);
    EXPECT_EQ(resource.use_count(), 3);
    ASSERT_TRUE(provider->BeginShutdown(providerReport));
    closeStarted = true;
    EXPECT_FALSE(provider->TryFinishShutdown(providerReport));
    borrow->Release();
    ASSERT_TRUE(host.BeginCloseScope(*scope, report));
    ASSERT_TRUE(host.TryFinishCloseScope(*scope, report));
    EXPECT_TRUE(cleanupRan);
    EXPECT_TRUE(captureDestroyed);
    EXPECT_EQ(resource.use_count(), 1);
    const auto canceled = waiting->Poll();
    ASSERT_TRUE(canceled);
    EXPECT_EQ(canceled->Kind, OutcomeKind::kCanceled);
    EXPECT_TRUE(provider->TryFinishShutdown(providerReport));
}
TEST(Load, LateBindingIgnoresAnUnrelatedQueuedDestruction)
{
    engine::EngineHost host;
    engine::HostOperationReport hostReport;
    ASSERT_TRUE(ecs::test::StartEcsHost(host, hostReport));
    const auto context = host.CreateContext(hostReport);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, hostReport);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    const auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto& graph = (*borrow)->Scenes();
    (*borrow)->Native().component<SceneReferences>();

    const auto makeReference = [](FieldId field, std::vector<PlacementId> placement, const ObjectKey& key)
    {
        const ReferenceRecipe reference{
            .Required = field == kSceneRequiredReferenceField,
            .Target = ResolvedTarget{.Instance = std::move(placement), .Object = key},
            .ExternalBinding = {},
            .TargetComponent = kSceneSpatialComponent,
        };
        return Ref(field, reference);
    };
    auto forward = makeReference(kSceneNullableReferenceField, {kB}, kFirst);
    const auto local = makeReference(kSceneRequiredReferenceField, {kA}, kFourth);
    forward.Fields.push_back(local.Fields.front());
    const auto unrelated = makeReference(kSceneRequiredReferenceField, {kA}, kSecond);
    const auto backward = makeReference(kSceneNullableReferenceField, {kA}, kFirst);
    const ComponentRecipe spatial{.Id = kSceneSpatialComponent, .Fields = {}};
    const auto a = LoadNodes(
        {
            Node(kFirst, {spatial, forward}),
            Node(kSecond, {spatial}),
            Node(kThird, {unrelated}),
            Node(kFourth, {spatial}),
        },
        {kA});
    const auto b = LoadNodes({Node(kFirst, {spatial, backward})}, {kB});
    const SceneRecipe composition{.Instances = {a.Recipe, b.Recipe}, .Dependencies = {}};

    std::optional<RequestReceipt> destruction;
    std::optional<EntityRef> retired;
    const auto subscription = graph.Subscribe(SceneListener{
        [&](const SceneChange& change) noexcept
        {
            if (change.Kind != SceneChangeKind::kAdded)
            {
                return;
            }
            if (const auto unrelatedNode = graph.Find(change.Instance, kSecond))
            {
                retired = *unrelatedNode;
                const auto queued = graph.Submit(Destroy{.Node = *unrelatedNode});
                ASSERT_TRUE(queued);
                destruction = *queued;
                EXPECT_FALSE(queued->Poll());
                EXPECT_TRUE(graph.Resolve(*unrelatedNode));
            }
            else
            {
                ASSERT_TRUE(destruction);
                const auto completed = destruction->Poll();
                ASSERT_TRUE(completed);
                EXPECT_EQ(completed->Kind, OutcomeKind::kSucceeded);
            }
        },
    });
    ASSERT_TRUE(subscription);

    SceneReport report;
    std::vector<InstanceBinding> published;
    EXPECT_TRUE(LoadSceneRecipe(graph, composition, published, report));
    ASSERT_TRUE(retired);
    EXPECT_FALSE(graph.Resolve(*retired));
    ASSERT_EQ(published.size(), 2U);
    const auto first = graph.Find(published.front().Instance, kFirst);
    const auto second = graph.Find(published.back().Instance, kFirst);
    const auto required = graph.Find(published.front().Instance, kFourth);
    const auto unrelatedOwner = graph.Find(published.front().Instance, kThird);
    ASSERT_TRUE(first && second && required && unrelatedOwner);
    const auto firstNative = graph.Resolve(*first);
    const auto secondNative = graph.Resolve(*second);
    const auto unrelatedNative = graph.Resolve(*unrelatedOwner);
    ASSERT_TRUE(firstNative && secondNative && unrelatedNative);
    EXPECT_EQ(firstNative->get<SceneReferences>().Nullable, second);
    EXPECT_EQ(firstNative->get<SceneReferences>().Required, required);
    EXPECT_EQ(secondNative->get<SceneReferences>().Nullable, first);
    EXPECT_EQ(unrelatedNative->get<SceneReferences>().Required, retired);
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::scene
