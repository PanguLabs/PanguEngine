#include "../ECS/EcsHostFixture.h"
#include "SceneContentFixture.h"

#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <ScenePlaySession.h>
#include <SceneTransform.h>
#include <SceneWorkspace.h>
#include <World.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <system_error>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace scene;
using namespace scene::test;

constexpr AssetId kEngineAsset{.High = 0, .Low = 14};
constexpr PlacementId kNewCompartment{.High = 0, .Low = 15};
constexpr FieldId kNumber{.High = 0, .Low = 16};
constexpr ValueTypeId kNumberType{.High = 0, .Low = 17};

const FieldSchema kSchema{
    {
        kComponent,
        {
            {kColor, {.Type = kColorType, .Kind = FieldKind::kValue, .TargetComponent = {}}},
            {kNumber, {.Type = kNumberType, .Kind = FieldKind::kValue, .TargetComponent = {}}},
            {kConnection, {.Type = kReferenceType, .Kind = FieldKind::kRequiredReference, .TargetComponent = {}}},
        },
    },
};

const FieldValue kDefault{.Type = kColorType, .Data = R"("grey")"};
const FieldValue kIncoming{.Type = kColorType, .Data = R"("red")"};
const FieldValue kTargetValue{.Type = kColorType, .Data = R"("green")"};

const std::filesystem::path kRootPath = "dock.scene";
const std::filesystem::path kShipPath = "ship.prefab";
const std::filesystem::path kEnginePath = std::filesystem::path{u8"场景"} / "engine.prefab";
const OverrideRecord kOrphan{
    .TopPlacement = kLeft,
    .Key = {.Object = {.Placements = {kNested}, .Node = kEngine}, .Component = kComponent, .Field = kColor},
    .OriginalValue = kIncoming,
};

FieldKey Color(PlacementId ship, PlacementId compartment)
{
    return {.Object = {.Placements = {ship, compartment}, .Node = kEngine}, .Component = kComponent, .Field = kColor};
}

FieldKey ColorAtSource()
{
    return {.Object = {.Placements = {}, .Node = kEngine}, .Component = kComponent, .Field = kColor};
}

FieldKey Bridge()
{
    return {.Object = {.Placements = {}, .Node = kBridge}, .Component = kComponent, .Field = kConnection};
}

ReferenceValue Link(PlacementId compartment)
{
    return {
        .Kind = ReferenceKind::kRequired,
        .Target = ReferenceTarget{.TopPlacement = kLeft, .Object = {.Placements = {compartment}, .Node = kEngine}},
        .ExternalBinding = {},
    };
}

DocumentPlacement Place(PlacementId id, AssetId asset)
{
    return {.Id = id, .Asset = asset, .Kind = PlacementKind::kPrefab, .Parent = {}};
}

class Editing : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code directoryError;
        std::filesystem::create_directories(kEnginePath.parent_path(), directoryError);
        ASSERT_FALSE(directoryError);

        ASSERT_NO_FATAL_FAILURE(
            Write(kRootPath,
                  {.Asset = kSceneAsset,
                   .Kind = DocumentKind::kScene,
                   .Nodes = {{
                       .Id = kBridge,
                       .Name = "Bridge",
                       .Parent = {},
                       .Components = {{
                           .Id = kComponent,
                           .Fields = {{.Id = kConnection, .Value = {.Type = kReferenceType, .Data = Link(kNested)}}},
                       }},
                   }},
                   .Placements = {Place(kLeft, kPrefabAsset), Place(kRight, kPrefabAsset)},
                   .Overrides = {kOrphan}}));
        ASSERT_NO_FATAL_FAILURE(Write(kShipPath, {.Asset = kPrefabAsset,
                                                  .Kind = DocumentKind::kPrefab,
                                                  .Nodes = {},
                                                  .Placements = {Place(kNested, kEngineAsset)},
                                                  .Overrides = {}}));
        ASSERT_NO_FATAL_FAILURE(
            Write(kEnginePath,
                  {.Asset = kEngineAsset,
                   .Kind = DocumentKind::kPrefab,
                   .Nodes = {{
                       .Id = kEngine,
                       .Name = "Engine",
                       .Parent = {},
                       .Components = {{.Id = kComponent,
                                       .Fields = {{.Id = kColor, .Value = kDefault},
                                                  {.Id = kNumber, .Value = {.Type = kNumberType, .Data = "42"}}}}},
                   }},
                   .Placements = {},
                   .Overrides = {}}));
        ASSERT_TRUE(Workspace().Open(kSceneAsset, kRootPath));
        ASSERT_TRUE(Workspace().Register(kPrefabAsset, kShipPath));
        ASSERT_TRUE(Workspace().Register(kEngineAsset, kEnginePath));
    }

    static void Write(const std::filesystem::path& path, const SceneDocument& document)
    {
        const auto bytes = EncodeDocument(document);
        ASSERT_TRUE(bytes);
        std::ofstream output(path, std::ios::binary);
        output << *bytes;
        output.close();
        ASSERT_TRUE(output);
    }

    static std::string ColorAt(const Composition& preview, const FieldKey& key)
    {
        const auto& nodes = preview.Recipe.Instances.at(0).Nodes;
        const auto node = std::ranges::find(nodes, key.Object, &NodeRecipe::Key);
        if (node != nodes.end())
        {
            const auto component = std::ranges::find(node->Components, key.Component, &ComponentRecipe::Id);
            if (component != node->Components.end())
            {
                const auto field = std::ranges::find(component->Fields, key.Field, &FieldRecipe::Id);
                if (field != component->Fields.end())
                {
                    return std::get<std::string>(field->Data);
                }
            }
        }
        ADD_FAILURE() << "Missing color in preview";
        return {};
    }

    [[nodiscard]] Status ReplaceCompartment()
    {
        return Workspace().Apply({
            .Document = kPrefabAsset,
            .Operations =
                {
                    {.Document = kPrefabAsset, .Change = DeletePlacement{.Placement = kNested}},
                    {
                        .Document = kPrefabAsset,
                        .Change = RestorePlacement{.Placement = Place(kNewCompartment, kEngineAsset)},
                    },
                },
        });
    }

    SceneWorkspace& Workspace() { return WorkspaceState; }

private:
    SceneWorkspace WorkspaceState{kSchema};
};

TEST_F(Editing, RebindCollisionAndUndo)
{
    ASSERT_TRUE(ReplaceCompartment());
    ASSERT_TRUE(Workspace().Save(kPrefabAsset));
    ASSERT_TRUE(Workspace().Save(kSceneAsset));
    ASSERT_TRUE(Workspace().Close(kSceneAsset));
    ASSERT_TRUE(Workspace().Open(kSceneAsset, kRootPath));
    const auto reopened = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(reopened);
    ASSERT_EQ(reopened->Overrides, std::vector{kOrphan});

    const auto from = Color(kLeft, kNested);
    const auto to = Color(kLeft, kNewCompartment);
    const auto other = Color(kRight, kNewCompartment);
    const auto replacementPreview = Workspace().Preview(kSceneAsset);
    EXPECT_EQ(ColorAt(replacementPreview, to), std::get<std::string>(kDefault.Data));
    EXPECT_EQ(ColorAt(replacementPreview, other), std::get<std::string>(kDefault.Data));

    ASSERT_TRUE(Workspace().Apply(
        {.Document = kSceneAsset, .Operations = {{.Document = kSceneAsset, .Change = SetField{to, kTargetValue}}}}));
    const auto beforeCollision = Workspace().Read(kSceneAsset);
    auto rebind = EditTransaction{.Document = kSceneAsset, .Operations = {}};
    ASSERT_TRUE(RebindOverride(rebind, from, to, CollisionChoice::kReport));
    const auto collision = Workspace().Apply(rebind);
    ASSERT_FALSE(collision);
    ASSERT_EQ(collision.error().Reason, EditErrorReason::kOverrideCollision);
    const auto& details = collision.error().Collision;
    if (!details)
    {
        FAIL() << "Missing values for collision";
    }
    EXPECT_EQ(details->Incoming, kOrphan);
    EXPECT_EQ(details->Target.OriginalValue, kTargetValue);
    EXPECT_EQ(Workspace().Read(kSceneAsset), beforeCollision);

    rebind.Operations.clear();
    ASSERT_TRUE(RebindOverride(rebind, from, to, CollisionChoice::kKeepTarget));
    ASSERT_TRUE(Workspace().Apply(rebind));
    EXPECT_EQ(ColorAt(Workspace().Preview(kSceneAsset), to), std::get<std::string>(kTargetValue.Data));
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Workspace().Read(kSceneAsset), beforeCollision);

    rebind.Operations.clear();
    ASSERT_TRUE(RebindOverride(rebind, from, to, CollisionChoice::kUseIncoming));
    ASSERT_TRUE(Workspace().Apply(rebind));
    const auto preview = Workspace().Preview(kSceneAsset);
    EXPECT_EQ(ColorAt(preview, to), std::get<std::string>(kIncoming.Data));
    EXPECT_EQ(ColorAt(preview, other), std::get<std::string>(kDefault.Data));
    EXPECT_EQ(ColorAt(Workspace().Preview(kEngineAsset), ColorAtSource()), std::get<std::string>(kDefault.Data));
    ASSERT_EQ(preview.Issues.size(), 1U);
    EXPECT_EQ(preview.Issues.front().Reason, ContentIssueReason::kUnresolvedReference);
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Workspace().Read(kSceneAsset), beforeCollision);
}

TEST_F(Editing, MultiDocumentTransaction)
{
    ASSERT_TRUE(ReplaceCompartment());
    const auto issuesAfterSourceDelete = Workspace().Preview(kSceneAsset).Issues;
    ASSERT_EQ(issuesAfterSourceDelete.size(), 2U);
    auto migration = EditTransaction{.Document = kSceneAsset, .Operations = {}};
    ASSERT_TRUE(
        RebindOverride(migration, Color(kLeft, kNested), Color(kLeft, kNewCompartment), CollisionChoice::kReport));
    ASSERT_TRUE(Workspace().Apply(migration));
    ASSERT_TRUE(Workspace().Undo());
    const auto restored = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored->Overrides.size(), 1U);
    EXPECT_EQ(restored->Overrides.front(), kOrphan);
    EXPECT_EQ(Workspace().Preview(kSceneAsset).Issues, issuesAfterSourceDelete);
    EXPECT_FALSE(Workspace().IsDirty(kSceneAsset));
    EXPECT_TRUE(Workspace().IsDirty(kPrefabAsset));

    const auto sourceBefore = Workspace().Read(kEngineAsset);
    auto const combined = EditTransaction{
        .Document = kSceneAsset,
        .Operations =
            {
                {.Document = kEngineAsset, .Change = SetField{.Key = ColorAtSource(), .Value = kTargetValue}},
                {.Document = kSceneAsset, .Change = RewriteReference{.Key = Bridge(), .Value = Link(kNewCompartment)}},
            },
    };
    ASSERT_TRUE(Workspace().Apply(combined));
    EXPECT_EQ(ColorAt(Workspace().Preview(kSceneAsset), Color(kRight, kNewCompartment)),
              std::get<std::string>(kTargetValue.Data));
    EXPECT_TRUE(Workspace().IsDirty(kSceneAsset));
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Workspace().Read(kEngineAsset), sourceBefore);
    EXPECT_EQ(Workspace().Read(kSceneAsset), restored);
    EXPECT_FALSE(Workspace().IsDirty(kSceneAsset));
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
}

TEST_F(Editing, RebindRejectsAnotherPlacementOrIncompatibleType)
{
    ASSERT_TRUE(ReplaceCompartment());
    const auto engineBefore = Workspace().Read(kEngineAsset);
    const auto sceneBefore = Workspace().Read(kSceneAsset);
    const auto from = Color(kLeft, kNested);

    auto edit = EditTransaction{.Document = kSceneAsset, .Operations = {}};
    EXPECT_FALSE(RebindOverride(edit, from, Color(kRight, kNewCompartment), CollisionChoice::kUseIncoming));
    EXPECT_TRUE(edit.Operations.empty());
    edit.Operations.push_back({
        .Document = kSceneAsset,
        .Change =
            OverrideRebind{.From = from, .To = Color(kRight, kNewCompartment), .Choice = CollisionChoice::kUseIncoming},
    });
    ASSERT_FALSE(Workspace().Apply(edit));
    EXPECT_EQ(Workspace().Read(kSceneAsset), sceneBefore);

    edit.Operations.clear();
    edit.Operations.push_back(
        {.Document = kEngineAsset, .Change = SetField{.Key = ColorAtSource(), .Value = kTargetValue}});
    auto incompatible = Color(kLeft, kNewCompartment);
    incompatible.Field = kNumber;
    ASSERT_TRUE(RebindOverride(edit, from, incompatible, CollisionChoice::kUseIncoming));
    const auto result = Workspace().Apply(edit);
    ASSERT_FALSE(result);
    const auto& issue = result.error().Content;
    if (!issue)
    {
        FAIL() << "Missing diagnostic for incompatible rebind";
    }
    EXPECT_EQ(issue->Reason, ContentIssueReason::kIncompatibleField);
    EXPECT_EQ(Workspace().Read(kSceneAsset), sceneBefore);
    EXPECT_EQ(Workspace().Read(kEngineAsset), engineBefore);
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
}

TEST_F(Editing, RebindReportsAndKeepsExistingTargetDespiteIncompatibleIncoming)
{
    ASSERT_TRUE(ReplaceCompartment());
    const auto from = Color(kLeft, kNested);
    auto to = Color(kLeft, kNewCompartment);
    to.Field = kNumber;
    const FieldValue number{.Type = kNumberType, .Data = "7"};
    ASSERT_TRUE(Workspace().Apply({
        .Document = kSceneAsset,
        .Operations = {{.Document = kSceneAsset, .Change = SetField{.Key = to, .Value = number}}},
    }));
    const auto original = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(original);

    auto edit = EditTransaction{.Document = kSceneAsset, .Operations = {}};
    ASSERT_TRUE(RebindOverride(edit, from, to, CollisionChoice::kReport));
    const auto report = Workspace().Apply(edit);
    ASSERT_FALSE(report);
    ASSERT_EQ(report.error().Reason, EditErrorReason::kOverrideCollision);
    const auto& records = report.error().Collision;
    if (!records)
    {
        FAIL() << "Missing values for collision";
    }
    EXPECT_EQ(records->Incoming, kOrphan);
    EXPECT_EQ(records->Target.OriginalValue, number);
    EXPECT_EQ(Workspace().Read(kSceneAsset), original);

    edit.Operations.clear();
    ASSERT_TRUE(RebindOverride(edit, from, to, CollisionChoice::kUseIncoming));
    const auto incompatible = Workspace().Apply(edit);
    ASSERT_FALSE(incompatible);
    EXPECT_EQ(incompatible.error().Reason, EditErrorReason::kContent);
    EXPECT_EQ(Workspace().Read(kSceneAsset), original);

    edit.Operations.clear();
    ASSERT_TRUE(RebindOverride(edit, from, to, CollisionChoice::kKeepTarget));
    ASSERT_TRUE(Workspace().Apply(edit));
    const auto kept = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(kept);
    EXPECT_EQ(kept->Overrides, std::vector{records->Target});
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_EQ(Workspace().Read(kSceneAsset), original);
}

TEST_F(Editing, DiscardOverrideAndUndoSourceDeletion)
{
    ASSERT_TRUE(ReplaceCompartment());
    const auto from = Color(kLeft, kNested);
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kSceneAsset, .Operations = {{.Document = kSceneAsset, .Change = DiscardOverride{from}}}}));
    const auto discarded = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(discarded);
    EXPECT_TRUE(discarded->Overrides.empty());
    const auto preview = Workspace().Preview(kSceneAsset);
    ASSERT_EQ(preview.Issues.size(), 1U);
    EXPECT_EQ(preview.Issues.front().Reason, ContentIssueReason::kUnresolvedReference);
    ASSERT_TRUE(Workspace().Undo());
    ASSERT_TRUE(Workspace().Undo());
    const auto recovered = Workspace().Preview(kSceneAsset);
    EXPECT_TRUE(recovered.Issues.empty());
    EXPECT_EQ(ColorAt(recovered, from), std::get<std::string>(kIncoming.Data));
    EXPECT_FALSE(Workspace().IsDirty(kPrefabAsset));
}

TEST_F(Editing, RestoreNodeAndInheritanceUseStableIdentity)
{
    const auto engine = Workspace().Read(kEngineAsset);
    ASSERT_TRUE(engine);
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kEngineAsset, .Operations = {{.Document = kEngineAsset, .Change = DeleteNode{kEngine}}}}));
    ASSERT_EQ(Workspace().Preview(kSceneAsset).Issues.size(), 2U);
    ASSERT_TRUE(
        Workspace().Apply({.Document = kEngineAsset,
                           .Operations = {{.Document = kEngineAsset, .Change = RestoreNode{engine->Nodes.front()}}}}));
    const auto from = Color(kLeft, kNested);
    const auto restored = Workspace().Preview(kSceneAsset);
    EXPECT_TRUE(restored.Issues.empty());
    EXPECT_EQ(ColorAt(restored, from), std::get<std::string>(kIncoming.Data));
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kSceneAsset, .Operations = {{.Document = kSceneAsset, .Change = RestoreInheritance{from}}}}));
    EXPECT_EQ(ColorAt(Workspace().Preview(kSceneAsset), from), std::get<std::string>(kDefault.Data));
}

TEST_F(Editing, RestoreNodeRejectsNewParentCycleAtomically)
{
    const auto sceneBefore = Workspace().Read(kSceneAsset);
    const auto engineBefore = Workspace().Read(kEngineAsset);
    constexpr NodeId kParent{.High = 0, .Low = 18};
    const DocumentNode child{.Id = kReplacement, .Name = "Child", .Parent = kParent, .Components = {}};
    const DocumentNode cyclicParent{.Id = kParent, .Name = "Parent", .Parent = kReplacement, .Components = {}};
    auto edit = EditTransaction{
        .Document = kSceneAsset,
        .Operations =
            {
                {.Document = kEngineAsset, .Change = SetField{.Key = ColorAtSource(), .Value = kTargetValue}},
                {.Document = kSceneAsset, .Change = RestoreNode{.Node = child}},
                {.Document = kSceneAsset, .Change = RestoreNode{.Node = cyclicParent}},
            },
    };
    const auto rejected = Workspace().Apply(edit);
    ASSERT_FALSE(rejected);
    const auto& issue = rejected.error().Content;
    if (!issue)
    {
        FAIL() << "Missing diagnostic for the authored parent cycle";
    }
    EXPECT_EQ(issue->Reason, ContentIssueReason::kParentCycle);
    EXPECT_EQ(Workspace().Read(kSceneAsset), sceneBefore);
    EXPECT_EQ(Workspace().Read(kEngineAsset), engineBefore);
    EXPECT_FALSE(Workspace().IsDirty(kSceneAsset));
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));

    auto parent = cyclicParent;
    parent.Parent.reset();
    edit.Operations.back().Change = RestoreNode{.Node = parent};
    ASSERT_TRUE(Workspace().Apply(edit));
    EXPECT_TRUE(Workspace().Preview(kSceneAsset).Issues.empty());
}

TEST_F(Editing, RestoreNodeAcceptsAcyclicEdgeBesideExistingParentCycle)
{
    auto onDisk = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(onDisk);
    constexpr NodeId kFirst{.High = 0, .Low = 18};
    constexpr NodeId kSecond{.High = 0, .Low = 19};
    onDisk->Nodes.push_back({.Id = kFirst, .Name = "First", .Parent = kSecond, .Components = {}});
    onDisk->Nodes.push_back({.Id = kSecond, .Name = "Second", .Parent = kFirst, .Components = {}});
    ASSERT_TRUE(Workspace().Close(kSceneAsset));
    ASSERT_NO_FATAL_FAILURE(Write(kRootPath, *onDisk));
    ASSERT_TRUE(Workspace().Open(kSceneAsset, kRootPath));
    const auto existing = Workspace().Preview(kSceneAsset);
    ASSERT_EQ(existing.Issues.size(), 1U);
    EXPECT_EQ(existing.Issues.front().Reason, ContentIssueReason::kParentCycle);

    const DocumentNode branch{.Id = kReplacement, .Name = "Branch", .Parent = kSecond, .Components = {}};
    ASSERT_TRUE(Workspace().Apply({
        .Document = kSceneAsset,
        .Operations = {{.Document = kSceneAsset, .Change = RestoreNode{.Node = branch}}},
    }));
    const auto preview = Workspace().Preview(kSceneAsset);
    ASSERT_EQ(preview.Issues.size(), 1U);
    EXPECT_EQ(preview.Issues.front().Reason, ContentIssueReason::kParentCycle);
}

TEST_F(Editing, UndoAcrossSaveUsesLatestDiskVersion)
{
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kEngineAsset,
         .Operations = {{.Document = kEngineAsset, .Change = SetField{ColorAtSource(), kTargetValue}}}}));
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    const auto close = Workspace().Close(kEngineAsset);
    ASSERT_FALSE(close);
    EXPECT_EQ(close.error().Reason, EditErrorReason::kDirtyDocument);
    ASSERT_TRUE(Workspace().Save(kEngineAsset));
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().Close(kEngineAsset));
    ASSERT_TRUE(Workspace().Open(kEngineAsset, kEnginePath));
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    EXPECT_EQ(ColorAt(Workspace().Preview(kEngineAsset), ColorAtSource()), std::get<std::string>(kDefault.Data));
    SceneWorkspace disk{kSchema};
    ASSERT_TRUE(disk.Open(kEngineAsset, kEnginePath));
    EXPECT_EQ(ColorAt(disk.Preview(kEngineAsset), ColorAtSource()), std::get<std::string>(kTargetValue.Data));
}

TEST_F(Editing, UndoLeavesAllDocumentsUntouchedWhenAReopenedVersionDiffers)
{
    const auto sceneBefore = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(sceneBefore);
    ASSERT_TRUE(Workspace().Apply({
        .Document = kSceneAsset,
        .Operations =
            {
                {.Document = kEngineAsset, .Change = SetField{ColorAtSource(), kTargetValue}},
                {.Document = kSceneAsset, .Change = RestoreInheritance{Color(kLeft, kNested)}},
            },
    }));
    ASSERT_TRUE(Workspace().Save(kSceneAsset));
    ASSERT_TRUE(Workspace().Close(kSceneAsset));
    ASSERT_NO_FATAL_FAILURE(Write(kRootPath, *sceneBefore));
    ASSERT_TRUE(Workspace().Open(kSceneAsset, kRootPath));

    const auto failed = Workspace().Undo();
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().Reason, EditErrorReason::kVersionChanged);
    EXPECT_EQ(Workspace().Read(kSceneAsset), sceneBefore);
    EXPECT_EQ(ColorAt(Workspace().Preview(kEngineAsset), ColorAtSource()), std::get<std::string>(kTargetValue.Data));
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
}

TEST_F(Editing, RedoRestoresAnUndoneTransactionUntilANewEdit)
{
    const EditTransaction first{
        .Document = kEngineAsset,
        .Operations = {{.Document = kEngineAsset, .Change = SetField{.Key = ColorAtSource(), .Value = kTargetValue}}},
    };
    const EditTransaction next{
        .Document = kSceneAsset,
        .Operations = {{.Document = kSceneAsset, .Change = RestoreInheritance{Color(kLeft, kNested)}}},
    };
    ASSERT_TRUE(Workspace().Apply(first));
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().CanRedo());
    ASSERT_TRUE(Workspace().Redo());
    EXPECT_FALSE(Workspace().CanRedo());
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    EXPECT_EQ(ColorAt(Workspace().Preview(kEngineAsset), ColorAtSource()), std::get<std::string>(kTargetValue.Data));
    ASSERT_TRUE(Workspace().Save(kEngineAsset));
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().Redo());
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().Undo());
    ASSERT_TRUE(Workspace().Apply(next));
    EXPECT_FALSE(Workspace().CanRedo());
    EXPECT_FALSE(Workspace().Redo());
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    EXPECT_TRUE(Workspace().IsDirty(kSceneAsset));
}

TEST_F(Editing, RedoRejectsAReopenedVersionWithoutReplayingOtherDocuments)
{
    ASSERT_TRUE(Workspace().Apply({
        .Document = kSceneAsset,
        .Operations =
            {
                {.Document = kEngineAsset, .Change = SetField{ColorAtSource(), kTargetValue}},
                {.Document = kSceneAsset, .Change = RestoreInheritance{Color(kLeft, kNested)}},
            },
    }));
    const auto editedScene = Workspace().Read(kSceneAsset);
    ASSERT_TRUE(editedScene);
    ASSERT_TRUE(Workspace().Undo());
    ASSERT_TRUE(Workspace().Close(kSceneAsset));
    ASSERT_NO_FATAL_FAILURE(Write(kRootPath, *editedScene));
    ASSERT_TRUE(Workspace().Open(kSceneAsset, kRootPath));
    const auto replay = Workspace().Redo();
    ASSERT_FALSE(replay);
    EXPECT_EQ(replay.error().Reason, EditErrorReason::kVersionChanged);
    EXPECT_TRUE(Workspace().CanRedo());
    EXPECT_EQ(Workspace().Read(kSceneAsset), editedScene);
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
}

TEST_F(Editing, ReplaysSeveralTransactionsInOrder)
{
    ASSERT_TRUE(
        Workspace().Apply({.Document = kEngineAsset,
                           .Operations = {{.Document = kEngineAsset,
                                           .Change = SetField{.Key = ColorAtSource(), .Value = kTargetValue}}}}));
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kSceneAsset,
         .Operations = {{.Document = kSceneAsset, .Change = RestoreInheritance{Color(kLeft, kNested)}}}}));
    ASSERT_TRUE(Workspace().Undo());
    ASSERT_TRUE(Workspace().Undo());
    EXPECT_FALSE(Workspace().CanUndo());
    EXPECT_FALSE(Workspace().IsDirty(kSceneAsset));
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(Workspace().Redo());
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    EXPECT_FALSE(Workspace().IsDirty(kSceneAsset));
    ASSERT_TRUE(Workspace().Redo());
    EXPECT_TRUE(Workspace().IsDirty(kSceneAsset));
    EXPECT_FALSE(Workspace().CanRedo());
}

TEST_F(Editing, SaveFailurePreservesPreviousFileAndMemory)
{
    const auto saved = Workspace().Read(kEngineAsset);
    ASSERT_TRUE(saved);
    ASSERT_TRUE(Workspace().Apply(
        {.Document = kEngineAsset,
         .Operations = {{.Document = kEngineAsset, .Change = SetField{ColorAtSource(), kTargetValue}}}}));
    const std::filesystem::path savedPath = "engine.previous.prefab";
    std::error_code fileError;
    std::filesystem::rename(kEnginePath, savedPath, fileError);
    ASSERT_FALSE(fileError);
    ASSERT_TRUE(std::filesystem::create_directory(kEnginePath, fileError));
    const auto savedFailure = Workspace().Save(kEngineAsset);
    ASSERT_FALSE(savedFailure);
    EXPECT_EQ(savedFailure.error().Reason, EditErrorReason::kVersionChanged);
    EXPECT_TRUE(Workspace().IsDirty(kEngineAsset));
    EXPECT_EQ(ColorAt(Workspace().Preview(kEngineAsset), ColorAtSource()), std::get<std::string>(kTargetValue.Data));
    SceneWorkspace previous{kSchema};
    ASSERT_TRUE(previous.Open(kEngineAsset, savedPath));
    EXPECT_EQ(previous.Read(kEngineAsset), saved);
    ASSERT_TRUE(std::filesystem::remove(kEnginePath, fileError));
    std::filesystem::rename(savedPath, kEnginePath, fileError);
    ASSERT_FALSE(fileError);
    ASSERT_TRUE(Workspace().Save(kEngineAsset));
    EXPECT_FALSE(Workspace().IsDirty(kEngineAsset));
    ASSERT_TRUE(previous.Close(kEngineAsset));
    ASSERT_TRUE(previous.Open(kEngineAsset, kEnginePath));
    EXPECT_EQ(previous.Read(kEngineAsset), Workspace().Read(kEngineAsset));
}

TEST_F(Editing, ReadsRegisteredDependenciesOnDemandAndPrefersMemory)
{
    const auto engineBefore = Workspace().Read(kEngineAsset);
    ASSERT_TRUE(engineBefore);
    ASSERT_TRUE(Workspace().Close(kEngineAsset));
    ASSERT_TRUE(Workspace().Register(kEngineAsset, kEnginePath));
    auto changed = *engineBefore;
    changed.Nodes.front().Components.front().Fields.front().Value = kTargetValue;
    ASSERT_NO_FATAL_FAILURE(Write(kEnginePath, changed));

    const auto inherited = Color(kRight, kNested);
    EXPECT_EQ(ColorAt(Workspace().Preview(kSceneAsset), inherited), std::get<std::string>(kTargetValue.Data));
    ASSERT_NO_FATAL_FAILURE(Write(kEnginePath, *engineBefore));
    EXPECT_EQ(ColorAt(Workspace().Preview(kSceneAsset), inherited), std::get<std::string>(kTargetValue.Data));
}
const ResolvedTarget kPositionLeft{.Instance = {}, .Object = {.Placements = {kLeft}, .Node = kEngine}};
const ResolvedTarget kPositionRight{.Instance = {}, .Object = {.Placements = {kRight}, .Node = kEngine}};
const ResolvedTarget kPositionReadOnly{.Instance = {}, .Object = {.Placements = {}, .Node = kBridge}};
constexpr AffineTransform kPositionOriginal{
    .Elements = {0, 2, 0, 0, -3, 0, 0, 0, 0, 0, 4, 0, 1, 2, 3, 1},
};
constexpr std::string_view kPositionRoot = "root.scene";
constexpr std::string_view kPositionKey = "/Game/root.scene";
constexpr std::string_view kPositionPrefab = "panel.prefab";

// NOLINTBEGIN(bugprone-unchecked-optional-access) 测试先用致命断言检查结果。
class EditorPosition : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, Report));
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        std::error_code error;
        Project = std::filesystem::absolute("EditorPosition-" + std::to_string(stamp), error);
        ASSERT_FALSE(error);
        ASSERT_TRUE(std::filesystem::create_directories(Project / "Assets", error)) << error.message();
        const DocumentField local{
            .Id = kSceneLocalTransformField,
            .Value = {.Type = kSceneAffineType, .Data = "[0,2,0,0,-3,0,0,0,0,0,4,0,1,2,3,1]"},
        };
        const DocumentComponent spatial{.Id = kSceneSpatialComponent, .Fields = {local}};
        ASSERT_NO_FATAL_FAILURE(
            Write(kPositionRoot, {.Asset = kSceneAsset,
                                  .Kind = DocumentKind::kScene,
                                  .Nodes = {{.Id = kBridge, .Name = "Read only", .Parent = {}, .Components = {}}},
                                  .Placements = {Place(kLeft, kPrefabAsset), Place(kRight, kPrefabAsset)},
                                  .Overrides = {}}));
        ASSERT_NO_FATAL_FAILURE(
            Write(kPositionPrefab, {.Asset = kPrefabAsset,
                                    .Kind = DocumentKind::kPrefab,
                                    .Nodes = {{.Id = kEngine, .Name = "Panel", .Parent = {}, .Components = {spatial}}},
                                    .Placements = {},
                                    .Overrides = {}}));
        std::ofstream(Project / "Project.toml") << "[project]\nid='00000000000000000000000000000001'\n";
        std::ofstream(Project / "AssetStage.json") << R"({
            "version":1,"mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
            "owners":[{"id":"game","domain":"Project"}],"initialMappings":[],"cook":{"roots":[]}})";
        ASSERT_NO_FATAL_FAILURE(RefreshDisk());
        Session.emplace(Host, Assets, Project, BuiltinSceneSchema(), module::ModuleId{});
        ASSERT_EQ(Session->OpenScene(kPositionKey, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    }

    void TearDown() override
    {
        if (Session)
        {
            EXPECT_TRUE(Session->Close());
        }
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }

    void Write(std::string_view key, const SceneDocument& document) const
    {
        const auto encoded = EncodeDocument(document);
        ASSERT_TRUE(encoded);
        std::ofstream output(Project / "Assets" / key, std::ios::binary);
        output << *encoded;
        output.close();
        ASSERT_TRUE(output);
    }

    [[nodiscard]] std::string Bytes(std::string_view key) const
    {
        std::ifstream input(Project / "Assets" / key, std::ios::binary);
        return {std::istreambuf_iterator<char>{input}, {}};
    }

    [[nodiscard]] pg::Result<AffineTransform> PreviewPose(const ResolvedTarget& target)
    {
        const auto& play = *Session->Play();
        const auto entity = play.FindPreview(target);
        if (!entity)
        {
            return std::unexpected(entity.error());
        }
        auto world = play.PreviewWorld().TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        return (*world)->Scenes().WorldTransform(*entity);
    }

    void RefreshDisk()
    {
        const auto author =
            asset_tools::ReadAuthorProject(Project / "Project.toml", Project / "AssetStage.json", "Windows");
        ASSERT_TRUE(author);
        ASSERT_TRUE(Assets.RefreshAuthor(*author));
    }

    [[nodiscard]] SceneDocumentSession& Documents() { return Session.value(); }
    [[nodiscard]] const std::filesystem::path& ProjectDirectory() const noexcept { return Project; }

private:
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    EditorAssetIndex Assets;
    std::optional<SceneDocumentSession> Session;
    std::filesystem::path Project;
};

TEST_F(EditorPosition, RightPlacementOnly)
{
    const auto prefab = Bytes(kPositionPrefab);
    ASSERT_FALSE(prefab.empty());
    ASSERT_EQ(PreviewPose(kPositionLeft), kPositionOriginal);
    ASSERT_EQ(PreviewPose(kPositionRight), kPositionOriginal);

    constexpr double kNewX = -9.25;
    ASSERT_TRUE(Documents().SetLocalPosition(kPositionRight, {kNewX, 2, 3}));
    const auto pose = PreviewPose(kPositionRight);
    ASSERT_TRUE(pose);
    const auto& after = *pose;
    EXPECT_EQ(after.Elements.at(12), kNewX);
    for (std::size_t index = 0; index < after.Elements.size(); ++index)
    {
        if (index != 12)
        {
            EXPECT_EQ(after.Elements.at(index), kPositionOriginal.Elements.at(index)) << index;
        }
    }
    EXPECT_EQ(PreviewPose(kPositionLeft), kPositionOriginal);
    auto& workspace = *Documents().Workspace();
    const auto root = workspace.Read(kSceneAsset);
    ASSERT_TRUE(root);
    ASSERT_EQ(root->Overrides.size(), 1U);
    EXPECT_EQ(root->Overrides.front().TopPlacement, kRight);
    EXPECT_TRUE(workspace.IsDirty(kSceneAsset));
    EXPECT_FALSE(workspace.IsDirty(kPrefabAsset));
    ASSERT_TRUE(Documents().Save());
    EXPECT_EQ(Bytes(kPositionPrefab), prefab);
}

TEST_F(EditorPosition, UndoSaveReopen)
{
    const auto before = Bytes(kPositionRoot);
    ASSERT_FALSE(before.empty());
    auto& documents = Documents();
    auto& workspace = *documents.Workspace();
    constexpr std::array<double, 3> kChanged{8, -5, 14};
    auto expected = kPositionOriginal;
    expected.Elements.at(12) = 8;
    expected.Elements.at(13) = -5;
    expected.Elements.at(14) = 14;
    EXPECT_FALSE(documents.SetLocalPosition(kPositionReadOnly, kChanged));
    ASSERT_TRUE(documents.SetLocalPosition(kPositionRight, {1, 2, 3}));
    ASSERT_FALSE(workspace.IsDirty(kSceneAsset));
    EXPECT_FALSE(workspace.Undo());

    documents.Select(kPositionRight.Object);
    ASSERT_TRUE(documents.SetLocalPosition(kPositionRight, kChanged));
    EXPECT_FALSE(documents.SetLocalPosition(kPositionRight, {0, std::numeric_limits<double>::infinity(), 0}));
    ASSERT_TRUE(documents.SetLocalPosition(kPositionRight, kChanged));
    EXPECT_EQ(PreviewPose(kPositionRight), expected);
    ASSERT_TRUE(workspace.Undo());
    EXPECT_EQ(PreviewPose(kPositionRight), kPositionOriginal);
    EXPECT_EQ(documents.Selection(), kPositionRight.Object);
    EXPECT_FALSE(workspace.IsDirty(kSceneAsset));
    EXPECT_FALSE(workspace.Undo());

    ASSERT_TRUE(documents.SetLocalPosition(kPositionRight, kChanged));
    const auto assets = ProjectDirectory() / "Assets";
    const auto moved = ProjectDirectory() / "MovedAssets";
    std::error_code error;
    std::filesystem::rename(assets, moved, error);
    ASSERT_FALSE(error);
    const auto rejected = documents.Save();
    EXPECT_FALSE(rejected);
    if (!rejected)
    {
        const auto* failure = std::get_if<EditError>(&rejected.error());
        EXPECT_NE(failure, nullptr);
        if (failure != nullptr)
        {
            // v2 在准备临时文件前先核对原文件的身份，目录已移走时应报告版本变化。
            EXPECT_EQ(failure->Reason, EditErrorReason::kVersionChanged);
        }
    }
    EXPECT_TRUE(workspace.IsDirty(kSceneAsset));
    EXPECT_EQ(PreviewPose(kPositionRight), expected);
    EXPECT_EQ(documents.Selection(), kPositionRight.Object);
    std::filesystem::rename(moved, assets, error);
    ASSERT_FALSE(error);
    EXPECT_EQ(Bytes(kPositionRoot), before);

    ASSERT_TRUE(documents.Save());
    EXPECT_FALSE(workspace.IsDirty(kSceneAsset));
    EXPECT_NE(Bytes(kPositionRoot), before);
    ASSERT_TRUE(documents.Close());
    ASSERT_NO_FATAL_FAILURE(RefreshDisk());
    ASSERT_EQ(documents.OpenScene(kPositionKey, DirtyChoice::kAsk).State, EditorOpenState::kOpened);
    EXPECT_EQ(PreviewPose(kPositionRight), expected);
    EXPECT_EQ(PreviewPose(kPositionLeft), kPositionOriginal);
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::editor
