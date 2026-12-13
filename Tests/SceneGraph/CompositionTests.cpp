#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <expected>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::scene::test
{
namespace
{
constexpr AssetId kDock{.Low = 1};
constexpr AssetId kShip{.Low = 2};
constexpr AssetId kEngine{.Low = 3};
constexpr AssetId kElsewhere{.Low = 4};
constexpr AssetId kOtherScene{.Low = 5};
constexpr PlacementId kA{.Low = 1};
constexpr PlacementId kB{.Low = 2};
constexpr PlacementId kLeft{.Low = 3};
constexpr PlacementId kRight{.Low = 4};
constexpr NodeId kMotor{.Low = 1};
constexpr NodeId kBridge{.Low = 2};
constexpr NodeId kReplacement{.Low = 3};
constexpr ComponentId kMotorComponent{.Low = 1};
constexpr ComponentId kLinks{.Low = 2};
constexpr FieldId kColor{.Low = 1};
constexpr FieldId kThrust{.Low = 2};
constexpr FieldId kRequired{.Low = 3};
constexpr FieldId kNullable{.Low = 4};
constexpr FieldId kResource{.Low = 5};
constexpr ValueTypeId kColorType{.Low = 1};
constexpr ValueTypeId kThrustType{.Low = 2};
constexpr ValueTypeId kReferenceType{.Low = 3};
constexpr ValueTypeId kResourceType{.Low = 4};
constexpr ValueTypeId kNewColorType{.Low = 5};

class Documents final : public ContentSource
{
public:
    std::map<AssetId, SceneDocument> Assets;
    std::vector<AssetId> Reads;

    std::expected<SceneDocument, ContentIssue> Read(AssetId asset) override
    {
        Reads.push_back(asset);
        const auto found = Assets.find(asset);
        if (found == Assets.end())
        {
            ContentIssue missing{};
            missing.Reason = ContentIssueReason::kMissingAsset;
            missing.Document = asset;
            return std::unexpected(std::move(missing));
        }
        return found->second;
    }
};

const FieldSchema kSchema{
    {
        kMotorComponent,
        {
            {kColor, {.Type = kColorType, .TargetComponent = {}}},
            {kThrust, {.Type = kThrustType, .TargetComponent = {}}},
            {kResource, {.Type = kResourceType, .Kind = FieldKind::kResource, .TargetComponent = {}}},
        },
    },
    {
        kLinks,
        {
            {kRequired, {.Type = kReferenceType, .Kind = FieldKind::kRequiredReference, .TargetComponent = {}}},
            {kNullable, {.Type = kReferenceType, .Kind = FieldKind::kNullableReference, .TargetComponent = {}}},
        },
    },
};

ObjectKey Object(NodeId node) { return {.Placements = {}, .Node = node}; }

ReferenceTarget Target(NodeId node, std::optional<PlacementId> top = {})
{
    return {.TopPlacement = top, .Object = Object(node)};
}

DocumentNode Node(NodeId id, std::vector<DocumentComponent> components = {}, std::string name = {})
{
    return {.Id = id, .Name = std::move(name), .Parent = {}, .Components = std::move(components)};
}

DocumentPlacement Place(PlacementId placement, AssetId asset, PlacementKind kind = PlacementKind::kPrefab)
{
    return {.Id = placement, .Asset = asset, .Kind = kind, .Parent = {}};
}

FieldValue Literal(ValueTypeId type, std::string json) { return {.Type = type, .Data = std::move(json)}; }

FieldValue Link(ReferenceKind kind, std::optional<ReferenceTarget> target = {}, std::string binding = {})
{
    auto reference = ReferenceValue{.Kind = kind, .Target = std::move(target), .ExternalBinding = std::move(binding)};
    return {.Type = kReferenceType, .Data = std::move(reference)};
}

const NodeRecipe* FindNode(const InstanceRecipe& instance, const ObjectKey& object)
{
    const auto found = std::ranges::find(instance.Nodes, object, &NodeRecipe::Key);
    return found == instance.Nodes.end() ? nullptr : &*found;
}

FieldRecipe FindField(const InstanceRecipe& instance, const ObjectKey& object, ComponentId component, FieldId field)
{
    const auto* node = FindNode(instance, object);
    if (node != nullptr)
    {
        const auto fields = std::ranges::find(node->Components, component, &ComponentRecipe::Id);
        if (fields != node->Components.end())
        {
            const auto value = std::ranges::find(fields->Fields, field, &FieldRecipe::Id);
            if (value != fields->Fields.end())
            {
                return *value;
            }
        }
    }
    ADD_FAILURE() << "Missing recipe field";
    return {};
}

ReferenceRecipe RecipeLink(const InstanceRecipe& instance, const ObjectKey& object, FieldId field)
{
    const auto value = FindField(instance, object, kLinks, field);
    const auto* reference = std::get_if<ReferenceRecipe>(&value.Data);
    if (reference == nullptr)
    {
        ADD_FAILURE() << "Recipe field has no reference value";
        return {};
    }
    return *reference;
}

std::string JsonField(const InstanceRecipe& instance, const ObjectKey& object, FieldId field)
{
    const auto value = FindField(instance, object, kMotorComponent, field);
    const auto* json = std::get_if<std::string>(&value.Data);
    if (json == nullptr)
    {
        ADD_FAILURE() << "Recipe field has no JSON value";
        return {};
    }
    return *json;
}

Documents Ships()
{
    Documents source;
    auto& engine = source.Assets[kEngine];
    engine.Asset = kEngine;
    engine.Kind = DocumentKind::kPrefab;
    const DocumentComponent motor{
        .Id = kMotorComponent,
        .Fields =
            {
                {.Id = kColor, .Value = Literal(kColorType, R"(["grey"])")},
                {.Id = kThrust, .Value = Literal(kThrustType, "100")},
            },
    };
    engine.Nodes.push_back(Node(kMotor, {motor}, "Engine"));

    auto& ship = source.Assets[kShip];
    ship.Asset = kShip;
    ship.Kind = DocumentKind::kPrefab;
    ship.Placements = {Place(kLeft, kEngine), Place(kRight, kEngine)};
    ship.Overrides.push_back({
        .TopPlacement = kLeft,
        .Key = {.Object = Object(kMotor), .Component = kMotorComponent, .Field = kColor},
        .OriginalValue = Literal(kColorType, R"(["blue"])"),
    });

    auto& dock = source.Assets[kDock];
    dock.Asset = kDock;
    dock.Placements = {Place(kA, kShip), Place(kB, kShip)};
    dock.Overrides.push_back({
        .TopPlacement = kA,
        .Key = {.Object = {.Placements = {kLeft}, .Node = kMotor}, .Component = kMotorComponent, .Field = kColor},
        .OriginalValue = Literal(kColorType, R"(["red"])"),
    });
    return source;
}

TEST(Composition, NestedOverrides)
{
    auto documents = Ships();
    auto& motor = documents.Assets.at(kEngine).Nodes.front();
    auto& fields = motor.Components.front().Fields;
    fields.at(1).Value.Data = "120";
    const ObjectKey port{.Placements = {kA, kLeft}, .Node = kMotor};
    const ObjectKey starboard{.Placements = {kA, kRight}, .Node = kMotor};
    const ObjectKey otherPort{.Placements = {kB, kLeft}, .Node = kMotor};
    const auto check = [&](std::string_view baseColor)
    {
        const auto composition = Compose(kDock, documents, kSchema);
        EXPECT_TRUE(composition.Issues.empty());
        ASSERT_EQ(composition.Recipe.Instances.size(), 1U);
        const auto& instance = composition.Recipe.Instances.front();
        EXPECT_EQ(JsonField(instance, port, kColor), R"(["red"])");
        EXPECT_EQ(JsonField(instance, otherPort, kColor), R"(["blue"])");
        EXPECT_EQ(JsonField(instance, starboard, kColor), baseColor);
        EXPECT_EQ(JsonField(instance, port, kThrust), "120");
        EXPECT_EQ(JsonField(instance, otherPort, kThrust), "120");
    };

    check(R"(["grey"])");
    EXPECT_EQ(documents.Reads, (std::vector{kDock, kShip, kEngine}));
    fields.front().Value.Data = R"(["red"])";
    check(R"(["red"])");
    fields.front().Value.Data = R"(["green"])";
    check(R"(["green"])");
    documents.Assets.at(kDock).Overrides.clear();
    const auto reset = Compose(kDock, documents, kSchema);
    ASSERT_TRUE(reset.Issues.empty());
    ASSERT_EQ(reset.Recipe.Instances.size(), 1U);
    EXPECT_EQ(JsonField(reset.Recipe.Instances.front(), port, kColor), R"(["blue"])");
}

TEST(Composition, ReferencePaths)
{
    auto documents = Ships();
    auto& dock = documents.Assets.at(kDock);
    dock.Placements.pop_back();
    auto& ship = documents.Assets.at(kShip);
    ship.Placements.erase(ship.Placements.begin());
    ship.Overrides.clear();
    const ReferenceTarget left{.TopPlacement = kA, .Object = {.Placements = {kLeft}, .Node = kMotor}};
    const DocumentComponent links{
        .Id = kLinks,
        .Fields =
            {
                {.Id = kRequired, .Value = Link(ReferenceKind::kRequired, left)},
                {.Id = kNullable, .Value = Link(ReferenceKind::kNullable, left)},
            },
    };
    dock.Nodes.push_back(Node(kBridge, {links}));

    const auto composition = Compose(kDock, documents, kSchema);
    ASSERT_EQ(composition.Issues.size(), 2U);
    const auto orphan =
        std::ranges::find(composition.Issues, ContentIssueReason::kMissingOverrideTarget, &ContentIssue::Reason);
    ASSERT_NE(orphan, composition.Issues.end());
    EXPECT_EQ(orphan->Document, kDock);
    EXPECT_EQ(orphan->Placements, (std::vector{kA, kLeft}));
    EXPECT_EQ(orphan->Node, kMotor);
    EXPECT_EQ(orphan->Field, kColor);
    const auto unresolved =
        std::ranges::find(composition.Issues, ContentIssueReason::kUnresolvedReference, &ContentIssue::Reason);
    ASSERT_NE(unresolved, composition.Issues.end());
    EXPECT_EQ(unresolved->Node, kBridge);
    EXPECT_EQ(unresolved->Field, kRequired);
    EXPECT_EQ(unresolved->Target, left);
    ASSERT_EQ(composition.Recipe.Instances.size(), 1U);
    const auto& instance = composition.Recipe.Instances.front();
    EXPECT_EQ(FindNode(instance, {.Placements = {kA, kLeft}, .Node = kMotor}), nullptr);
    EXPECT_EQ(RecipeLink(instance, Object(kBridge), kNullable), ReferenceRecipe{});
    EXPECT_EQ(documents.Assets.at(kDock).Overrides.size(), 1U);
}

TEST(Composition, Cycles)
{
    auto prefabs = Ships();
    prefabs.Assets.at(kEngine).Placements = {Place(kB, kShip)};
    const auto prefabCycle = Compose(kDock, prefabs, kSchema);
    const auto cycle =
        std::ranges::find(prefabCycle.Issues, ContentIssueReason::kPlacementCycle, &ContentIssue::Reason);
    ASSERT_NE(cycle, prefabCycle.Issues.end());
    EXPECT_EQ(cycle->Placements, (std::vector{kA, kLeft, kB}));

    Documents scenes;
    const auto self = Target(kBridge);
    const auto first = Target(kBridge, kA);
    const auto second = Target(kBridge, kB);
    auto& internal = scenes.Assets[kOtherScene];
    internal.Asset = kOtherScene;
    const DocumentComponent links{
        .Id = kLinks,
        .Fields = {{.Id = kRequired, .Value = Link(ReferenceKind::kRequired, self)}},
    };
    internal.Nodes.push_back(Node(kBridge, {links}));
    const FieldKey connection{.Object = Object(kBridge), .Component = kLinks, .Field = kRequired};
    auto& dock = scenes.Assets[kDock];
    dock.Asset = kDock;
    dock.Placements = {Place(kA, kOtherScene, PlacementKind::kScene), Place(kB, kOtherScene, PlacementKind::kScene)};
    dock.Overrides = {
        {.TopPlacement = kA, .Key = connection, .OriginalValue = Link(ReferenceKind::kRequired, second)},
        {.TopPlacement = kB, .Key = connection, .OriginalValue = Link(ReferenceKind::kRequired, first)},
    };

    const auto startupCycle = Compose(kDock, scenes, kSchema);
    ASSERT_EQ(startupCycle.Issues.size(), 1U);
    const auto& issue = startupCycle.Issues.front();
    EXPECT_EQ(issue.Reason, ContentIssueReason::kStartupCycle);
    const ResolvedTarget targetA{.Instance = {kA}, .Object = Object(kBridge)};
    const ResolvedTarget targetB{.Instance = {kB}, .Object = Object(kBridge)};
    const std::vector<StartupDependency> cycleEdges{
        {.Instance = {kA}, .Cause = connection, .Target = targetB},
        {.Instance = {kB}, .Cause = connection, .Target = targetA},
    };
    EXPECT_EQ(issue.DependencyCycle, cycleEdges);

    dock.Overrides.pop_back();
    dock.Nodes.push_back(Node(kMotor));
    dock.Placements.front().Parent = kMotor;
    const auto ordered = Compose(kDock, scenes, kSchema);
    ASSERT_TRUE(ordered.Issues.empty());
    ASSERT_EQ(ordered.Recipe.Instances.size(), 3U);
    EXPECT_TRUE(ordered.Recipe.Instances.at(0).Placement.empty());
    EXPECT_EQ(ordered.Recipe.Instances.at(1).Placement, std::vector{kB});
    const auto& dependent = ordered.Recipe.Instances.at(2);
    EXPECT_EQ(dependent.Placement, std::vector{kA});
    EXPECT_EQ(dependent.Anchor, (ResolvedTarget{.Instance = {}, .Object = Object(kMotor)}));
    const auto* bridge = FindNode(dependent, Object(kBridge));
    ASSERT_NE(bridge, nullptr);
    EXPECT_FALSE(bridge->Parent.has_value());
    EXPECT_EQ(RecipeLink(dependent, Object(kBridge), kRequired).Target, targetB);

    internal.Nodes.front().Components.front().Fields.front().Value = Link(ReferenceKind::kRequired, Target(kMotor));
    auto back = internal.Nodes.front();
    back.Id = kMotor;
    back.Components.front().Fields.front().Value = Link(ReferenceKind::kRequired, self);
    internal.Nodes.push_back(std::move(back));
    const auto local = Compose(kOtherScene, scenes, kSchema);
    EXPECT_TRUE(local.Issues.empty());
    EXPECT_TRUE(local.Recipe.Dependencies.empty());
}

TEST(Composition, AnchorsRequireTheirTargetsAtStartup)
{
    Documents scenes;
    auto& room = scenes.Assets[kOtherScene];
    room.Asset = kOtherScene;
    room.Nodes.push_back(Node(kMotor));

    auto& dock = scenes.Assets[kDock];
    dock.Asset = kDock;
    dock.Placements = {Place(kA, kOtherScene, PlacementKind::kScene), Place(kB, kOtherScene, PlacementKind::kScene)};
    dock.Placements.front().Parent = kBridge;
    const DocumentComponent links{
        .Id = kLinks,
        .Fields = {{.Id = kRequired, .Value = Link(ReferenceKind::kRequired, Target(kMotor, kB))}},
    };
    dock.Nodes.push_back(Node(kBridge, {links}));

    const auto ordered = Compose(kDock, scenes, kSchema);
    ASSERT_TRUE(ordered.Issues.empty());
    ASSERT_EQ(ordered.Recipe.Instances.size(), 3U);
    EXPECT_EQ(ordered.Recipe.Instances.at(0).Placement, std::vector{kB});
    EXPECT_TRUE(ordered.Recipe.Instances.at(1).Placement.empty());
    EXPECT_EQ(ordered.Recipe.Instances.at(2).Placement, std::vector{kA});
    const ResolvedTarget bridge{.Instance = {}, .Object = Object(kBridge)};
    const ResolvedTarget motorA{.Instance = {kA}, .Object = Object(kMotor)};
    const ResolvedTarget motorB{.Instance = {kB}, .Object = Object(kMotor)};
    const FieldKey connection{.Object = Object(kBridge), .Component = kLinks, .Field = kRequired};
    const StartupDependency anchor{.Instance = {kA}, .Cause = PlacementAnchor{}, .Target = bridge};
    const std::vector<StartupDependency> startup{
        {.Instance = {}, .Cause = connection, .Target = motorB},
        anchor,
    };
    EXPECT_EQ(ordered.Recipe.Dependencies, startup);
    EXPECT_EQ(ordered.Recipe.Instances.at(2).Anchor, bridge);

    dock.Nodes.front().Components.front().Fields.front().Value = Link(ReferenceKind::kRequired, Target(kMotor, kA));
    const auto cyclic = Compose(kDock, scenes, kSchema);
    ASSERT_EQ(cyclic.Issues.size(), 1U);
    const auto& issue = cyclic.Issues.front();
    EXPECT_EQ(issue.Reason, ContentIssueReason::kStartupCycle);
    EXPECT_EQ(issue.Document, kDock);
    EXPECT_EQ(issue.SourceAsset, kOtherScene);
    EXPECT_EQ(issue.Placements, std::vector{kA});
    EXPECT_EQ(issue.Target, Target(kBridge));
    const std::vector<StartupDependency> cycle{
        {.Instance = {}, .Cause = connection, .Target = motorA},
        anchor,
    };
    EXPECT_EQ(issue.DependencyCycle, cycle);
}

TEST(Composition, SourceEditsKeepStableTargets)
{
    auto documents = Ships();
    auto& engine = documents.Assets.at(kEngine);
    engine.Nodes.front().Name = "Renamed";
    engine.Nodes.front().Parent = kBridge;
    engine.Nodes.push_back(Node(kBridge, {}, "Support"));
    engine.Nodes.front().Components.front().Fields.push_back(
        {.Id = kResource, .Value = Literal(kResourceType, R"("mesh/engine")")});
    const ObjectKey port{.Placements = {kA, kLeft}, .Node = kMotor};
    const auto edited = Compose(kDock, documents, kSchema);
    ASSERT_TRUE(edited.Issues.empty());
    ASSERT_EQ(edited.Recipe.Instances.size(), 1U);
    const auto& instance = edited.Recipe.Instances.front();
    const auto* renamed = FindNode(instance, port);
    ASSERT_NE(renamed, nullptr);
    EXPECT_EQ(renamed->Name, "Renamed");
    EXPECT_EQ(renamed->Parent, (ObjectKey{.Placements = {kA, kLeft}, .Node = kBridge}));
    EXPECT_EQ(JsonField(instance, port, kColor), R"(["red"])");
    const auto resource = FindField(instance, port, kMotorComponent, kResource);
    const auto* key = std::get_if<ResourceKey>(&resource.Data);
    ASSERT_NE(key, nullptr);
    EXPECT_EQ(key->Value, "mesh/engine");

    engine.Nodes.front().Id = kReplacement;
    const auto replaced = Compose(kDock, documents, kSchema);
    ASSERT_EQ(replaced.Recipe.Instances.size(), 1U);
    EXPECT_EQ(FindNode(replaced.Recipe.Instances.front(), port), nullptr);
    EXPECT_EQ(JsonField(replaced.Recipe.Instances.front(), {.Placements = {kA, kLeft}, .Node = kReplacement}, kColor),
              R"(["grey"])");
    EXPECT_EQ(replaced.Issues.size(), 3U);
}

TEST(Composition, OuterOverrideKeepsIncompatibleInnerIssue)
{
    auto documents = Ships();
    documents.Assets.at(kDock).Placements.pop_back();
    auto& color = documents.Assets.at(kEngine).Nodes.front().Components.front().Fields.front().Value;
    color = Literal(kNewColorType, "25");
    auto schema = kSchema;
    schema.at(kMotorComponent).at(kColor).Type = kNewColorType;
    const ObjectKey port{.Placements = {kA, kLeft}, .Node = kMotor};
    const auto inherited = Compose(kDock, documents, schema);
    ASSERT_EQ(inherited.Issues.size(), 2U);
    ASSERT_EQ(inherited.Recipe.Instances.size(), 1U);
    EXPECT_EQ(JsonField(inherited.Recipe.Instances.front(), port, kColor), "25");

    documents.Assets.at(kDock).Overrides.front().OriginalValue = Literal(kNewColorType, "50");
    const auto composed = Compose(kDock, documents, schema);
    ASSERT_EQ(composed.Issues.size(), 1U);
    const auto& issue = composed.Issues.front();
    EXPECT_EQ(issue.Reason, ContentIssueReason::kIncompatibleField);
    EXPECT_EQ(issue.Document, kShip);
    EXPECT_EQ(issue.SourceAsset, kEngine);
    EXPECT_EQ(issue.Placements, (std::vector{kA, kLeft}));
    ASSERT_EQ(composed.Recipe.Instances.size(), 1U);
    EXPECT_EQ(JsonField(composed.Recipe.Instances.front(), port, kColor), "50");

    documents.Assets[kElsewhere].Asset = kElsewhere;
    documents.Reads.clear();
    EXPECT_TRUE(Compose(kElsewhere, documents, schema).Issues.empty());
    EXPECT_EQ(documents.Reads, std::vector{kElsewhere});
}

TEST(Composition, ExternalBindingKeepsSchemaConstraints)
{
    Documents source;
    auto& dock = source.Assets[kDock];
    dock.Asset = kDock;
    const DocumentComponent links{
        .Id = kLinks,
        .Fields =
            {
                {.Id = kRequired, .Value = Link(ReferenceKind::kExternal, {}, "pilot")},
                {.Id = kNullable, .Value = Link(ReferenceKind::kExternal, {}, "observer")},
            },
    };
    dock.Nodes.push_back(Node(kBridge, {links}));
    auto schema = kSchema;
    schema.at(kLinks).at(kRequired).TargetComponent = kMotorComponent;
    const auto composition = Compose(kDock, source, schema);
    ASSERT_TRUE(composition.Issues.empty());
    ASSERT_EQ(composition.Recipe.Instances.size(), 1U);
    const auto& instance = composition.Recipe.Instances.front();
    const auto pilot = RecipeLink(instance, Object(kBridge), kRequired);
    EXPECT_TRUE(pilot.Required);
    EXPECT_FALSE(pilot.Target.has_value());
    EXPECT_EQ(pilot.ExternalBinding, "pilot");
    EXPECT_EQ(pilot.TargetComponent, kMotorComponent);
    const auto observer = RecipeLink(instance, Object(kBridge), kNullable);
    EXPECT_FALSE(observer.Required);
    EXPECT_FALSE(observer.Target.has_value());
    EXPECT_EQ(observer.ExternalBinding, "observer");
    EXPECT_TRUE(composition.Recipe.Dependencies.empty());
    dock.Nodes.front().Components.front().Fields.front().Value = Link(ReferenceKind::kExternal);
    const auto invalid = Compose(kDock, source, schema);
    ASSERT_EQ(invalid.Issues.size(), 1U);
    EXPECT_EQ(invalid.Issues.front().Reason, ContentIssueReason::kInvalidValue);
}

TEST(Composition, RejectsMalformedUtf8BindingInMemoryAndOnDisk)
{
    Documents source;
    auto& dock = source.Assets[kDock];
    dock.Asset = kDock;
    const DocumentComponent links{
        .Id = kLinks,
        .Fields = {{.Id = kRequired, .Value = Link(ReferenceKind::kExternal, {}, std::string(1, '\xFF'))}},
    };
    dock.Nodes.push_back(Node(kBridge, {links}));

    const auto encoded = EncodeDocument(dock);
    ASSERT_FALSE(encoded.has_value());
    EXPECT_EQ(encoded.error().Reason, ContentIssueReason::kInvalidValue);
    const auto composed = Compose(kDock, source, kSchema);
    ASSERT_EQ(composed.Issues.size(), 1U);
    EXPECT_EQ(composed.Issues.front().Reason, encoded.error().Reason);
    EXPECT_EQ(composed.Issues.front().Field, kRequired);

    dock.Nodes.front().Components.front().Fields.front().Value = Link(ReferenceKind::kExternal, {}, "驾驶员");
    const auto valid = Compose(kDock, source, kSchema);
    ASSERT_TRUE(valid.Issues.empty());
    ASSERT_EQ(valid.Recipe.Instances.size(), 1U);
    EXPECT_EQ(RecipeLink(valid.Recipe.Instances.front(), Object(kBridge), kRequired).ExternalBinding, "驾驶员");
}

TEST(Composition, RequiredReferenceUsesFinalAuthoringScope)
{
    auto documents = Ships();
    auto& dock = documents.Assets.at(kDock);
    dock.Placements = {Place(kA, kEngine), Place(kB, kEngine)};
    dock.Overrides.clear();
    auto& engine = documents.Assets.at(kEngine);
    const DocumentComponent links{
        .Id = kLinks,
        .Fields = {{.Id = kRequired, .Value = Link(ReferenceKind::kRequired, Target(kMotor))}},
    };
    engine.Nodes.push_back(Node(kBridge, {links}));
    auto schema = kSchema;
    schema.at(kLinks).at(kRequired).TargetComponent = kMotorComponent;
    const auto repeated = Compose(kDock, documents, schema);
    ASSERT_TRUE(repeated.Issues.empty());
    ASSERT_EQ(repeated.Recipe.Instances.size(), 1U);
    for (const auto placement : {kA, kB})
    {
        const auto reference =
            RecipeLink(repeated.Recipe.Instances.front(), {.Placements = {placement}, .Node = kBridge}, kRequired);
        EXPECT_TRUE(reference.Required);
        EXPECT_EQ(reference.Target,
                  (ResolvedTarget{.Instance = {}, .Object = {.Placements = {placement}, .Node = kMotor}}));
        EXPECT_EQ(reference.TargetComponent, kMotorComponent);
    }

    engine.Nodes.erase(engine.Nodes.begin());
    dock.Nodes.push_back(Node(kReplacement, {{.Id = kMotorComponent, .Fields = {}}}));
    dock.Overrides.push_back({
        .TopPlacement = kA,
        .Key = {.Object = Object(kBridge), .Component = kLinks, .Field = kRequired},
        .OriginalValue = Link(ReferenceKind::kRequired, Target(kReplacement)),
    });
    const auto overridden = Compose(kDock, documents, schema);
    ASSERT_EQ(overridden.Issues.size(), 1U);
    const auto& missing = overridden.Issues.front();
    EXPECT_EQ(missing.Reason, ContentIssueReason::kUnresolvedReference);
    EXPECT_EQ(missing.Document, kEngine);
    EXPECT_EQ(missing.Placements, std::vector{kB});
    ASSERT_EQ(overridden.Recipe.Instances.size(), 1U);
    const auto bound =
        RecipeLink(overridden.Recipe.Instances.front(), {.Placements = {kA}, .Node = kBridge}, kRequired);
    EXPECT_TRUE(bound.Required);
    EXPECT_EQ(bound.Target, (ResolvedTarget{.Instance = {}, .Object = Object(kReplacement)}));
    EXPECT_EQ(bound.TargetComponent, kMotorComponent);

    dock.Nodes.front().Components.clear();
    const auto incompatible = Compose(kDock, documents, schema);
    ASSERT_EQ(incompatible.Issues.size(), 2U);
    EXPECT_EQ(incompatible.Issues.front().Reason, ContentIssueReason::kReferenceTypeMismatch);
    EXPECT_EQ(incompatible.Issues.front().Document, kDock);
    EXPECT_EQ(incompatible.Issues.front().Placements, std::vector{kA});
}

TEST(Composition, RejectsMalformedNullableReferenceFromMemory)
{
    Documents source;
    auto& dock = source.Assets[kDock];
    dock.Asset = kDock;
    const auto malformed = Target(kReplacement, PlacementId{});
    const DocumentComponent links{
        .Id = kLinks,
        .Fields = {{.Id = kNullable, .Value = Link(ReferenceKind::kNullable, malformed)}},
    };
    dock.Nodes.push_back(Node(kBridge, {links}));
    const auto composition = Compose(kDock, source, kSchema);
    ASSERT_EQ(composition.Issues.size(), 1U);
    EXPECT_EQ(composition.Issues.front().Reason, ContentIssueReason::kInvalidIdentity);
    EXPECT_EQ(composition.Issues.front().Field, kNullable);
    EXPECT_EQ(composition.Issues.front().Target, malformed);
}
} // namespace
} // namespace pg::scene::test
