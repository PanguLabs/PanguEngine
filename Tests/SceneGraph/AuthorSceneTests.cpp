#include "../ECS/EcsHostFixture.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <AuthorScene.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleIdentity.h>
#include <SceneBuiltinSchema.h>
#include <SceneComponentBinding.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <World.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace pg::asset_tools::test
{
namespace
{
constexpr AssetId kRoot{.Low = 0x1000};
constexpr scene::PlacementId kLeft{.Low = 0x1010};
constexpr scene::PlacementId kDoor{.Low = 0x1020};
const scene::FieldKey kMaterial{
    .Object = {.Placements = {kDoor}, .Node = {.Low = 0x2001}},
    .Component = scene::kSceneRenderableComponent,
    .Field = scene::kSceneMaterialField,
};

[[nodiscard]] std::optional<scene::ResourceProduct> Resource(const scene::Composition& composition,
                                                             scene::PlacementId placement, scene::FieldId id)
{
    for (const auto& instance : composition.Recipe.Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            if (node.Key.Placements.size() != 1 || node.Key.Placements.front() != placement)
            {
                continue;
            }
            for (const auto& component : node.Components)
            {
                const auto field = std::ranges::find(component.Fields, id, &scene::FieldRecipe::Id);
                if (field != component.Fields.end())
                {
                    if (const auto* key = std::get_if<scene::ResourceKey>(&field->Data))
                    {
                        EXPECT_TRUE(key->Value.empty());
                        return key->Product;
                    }
                }
            }
        }
    }
    return {};
}

class AuthorScene : public AssetWorkspace
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(AssetWorkspace::SetUp());
        const auto& project = WorkspaceRoot();
        ASSERT_NO_FATAL_FAILURE(WriteOriginFixture(project / "Assets"));
        const auto sceneText = ReplaceFixtureValue(
            kOriginScene, R"("placements":[{"id")",
            R"("placements":[{"id":"00000000000000000000000000001010","asset":"00000000000000000000000000002000",
               "kind":"prefab","parent":null},{"id")");
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "Assets/Scenes/origin.scene", sceneText));
        ASSERT_NO_FATAL_FAILURE(
            WriteAssetFixture(project / "Project.toml", "[project]\nid='00000000000000000000000000000001'\n"));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(project / "AssetStage.json", R"({
            "version":1,"mounts":[{"virtualPrefix":"/Game","physicalRoot":"Assets","owner":"game","readOnly":false}],
            "owners":[{"id":"game","domain":"Project"}],"initialMappings":[],"cook":{"roots":[]}})"));
        const auto policy = ReadAuthorProject(project / "Project.toml", project / "AssetStage.json", "Windows");
        ASSERT_TRUE(policy);
        ASSERT_TRUE(Index.RefreshAuthor(*policy));
        ASSERT_TRUE(ecs::test::StartEcsHost(Host, Report));
        Documents = std::make_unique<editor::SceneDocumentSession>(Host, Index, project, scene::BuiltinSceneSchema(),
                                                                   module::ModuleId{});
        ASSERT_EQ(Session().OpenScene("/Game/scenes/origin.scene", editor::DirtyChoice::kAsk).State,
                  editor::EditorOpenState::kOpened);
        Session().Select(kMaterial.Object);
    }

    void TearDown() override
    {
        if (Documents)
        {
            EXPECT_TRUE(Documents->Close());
            Documents.reset();
            EXPECT_TRUE(Host.BeginShutdown(Report));
            EXPECT_TRUE(Host.TryFinishShutdown(Report));
        }
    }
    [[nodiscard]] editor::SceneDocumentSession& Session() { return *Documents; }
    [[nodiscard]] const editor::EditorAssetIndex& Assets() const { return Index; }

private:
    editor::EditorAssetIndex Index;
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    std::unique_ptr<editor::SceneDocumentSession> Documents;
};

TEST_F(AuthorScene, LiveOverride)
{
    auto& session = Session();
    const auto before = *session.AuthoringScene();
    ASSERT_TRUE(before.Issues.empty());
    const auto leftMesh = Resource(before, kLeft, scene::kSceneMeshField);
    const auto doorMesh = Resource(before, kDoor, scene::kSceneMeshField);
    const auto leftMaterial = Resource(before, kLeft, scene::kSceneMaterialField);
    const auto doorMaterial = Resource(before, kDoor, scene::kSceneMaterialField);
    if (!leftMesh || !leftMaterial || !doorMaterial)
    {
        FAIL() << "缺少类型化的 Mesh 或 Material";
    }
    EXPECT_EQ(leftMesh, doorMesh);
    EXPECT_NE(leftMaterial, doorMaterial);
    EXPECT_EQ(leftMesh->Kind, "Mesh");
    EXPECT_EQ(leftMesh->Load, scene::ResourceLoad::kSoft);
    EXPECT_EQ(leftMesh->Location, scene::ResourceLocation::kLocal);
    EXPECT_EQ(leftMaterial->Kind, "Material");
    EXPECT_EQ(leftMaterial->Load, scene::ResourceLoad::kSoft);
    EXPECT_EQ(leftMaterial->Asset.at(14), std::byte{0x60});
    EXPECT_EQ(doorMaterial->Asset.back(), std::byte{1});
    const scene::ResolvedTarget target{.Instance = {}, .Object = kMaterial.Object};
    const auto entity = session.Play()->FindPreview(target);
    ASSERT_TRUE(entity);
    const auto original = session.Workspace()->Read(kRoot);
    ASSERT_TRUE(original);
    const auto drag = session.BeginAssetDrag("/Game/materials/brick.material");
    if (!drag)
    {
        FAIL() << "无法拖动材质";
    }
    ASSERT_TRUE(session.DropAsset(*drag, kMaterial));
    const auto afterDrop = Resource(*session.AuthoringScene(), kDoor, scene::kSceneMaterialField);
    EXPECT_EQ(afterDrop, leftMaterial);
    EXPECT_EQ(Resource(*session.AuthoringScene(), kLeft, scene::kSceneMaterialField), leftMaterial);
    EXPECT_EQ(session.Play()->FindPreview(target), entity);
    EXPECT_TRUE(session.Workspace()->IsDirty(kRoot));
    const auto roots = editor::PreviewRoots(session.AuthoringScene());
    ASSERT_EQ(roots.size(), 2U);
    EXPECT_EQ(roots.back().Asset.Low, 0x6000U);
    auto selection = Assets().Author()->Selection();
    selection.Roots = roots;
    const auto preview = PlanCook(Assets().Disk(), selection);
    ASSERT_TRUE(preview) << preview.error().Issue.Reason;
    const auto sceneCookCount = std::ranges::count(preview->Products, AssetKind::kScene, &PlannedProduct::Kind);
    EXPECT_EQ(sceneCookCount, 0U);
    // 独立 Game 仍按磁盘规划原始材质，未保存的覆盖不能改写它的闭包。
    constexpr std::array kDiskRoots{ProductId{.Asset = kRoot}};
    selection.Roots = kDiskRoots;
    AssetRegistry registry;
    const auto disk = PlanCook(registry.Refresh(Assets().Author()->Scan()), selection);
    ASSERT_TRUE(disk);
    EXPECT_TRUE(std::ranges::contains(disk->Products, editor::AuthorProduct(*doorMaterial), &PlannedProduct::Id));
    EXPECT_FALSE(session.Workspace()->IsDirty({.Low = 0x2000}));
    scene::SceneReport report;
    ASSERT_TRUE(session.Play()->RequestPlay());
    ASSERT_TRUE(session.Play()->PumpPlay(report));
    const auto simulated = session.Play()->FindPlay(target);
    ASSERT_TRUE(simulated);
    ASSERT_TRUE(session.Workspace()->Undo());
    EXPECT_EQ(session.Play()->FindPlay(target), simulated);
    {
        auto world = session.Play()->PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        (*world)->Native().component<scene::SceneRenderable>();
        const auto node = (*world)->Scenes().Resolve(*simulated);
        ASSERT_TRUE(node);
        const auto* renderable = node->try_get<scene::SceneRenderable>();
        ASSERT_NE(renderable, nullptr);
        EXPECT_EQ(renderable->Material.Product, leftMaterial);
    }

    EXPECT_EQ(session.Workspace()->Read(kRoot), original);
    EXPECT_EQ(Resource(*session.AuthoringScene(), kDoor, scene::kSceneMaterialField), doorMaterial);
}

TEST_F(AuthorScene, MissingOverridePreservesPolicy)
{
    auto& session = Session();
    constexpr std::string_view kValue =
        R"({"asset":"1234567890abcdef1234567890abcdef","subId":17,"load":"Hard","location":"External","scope":"EditorOnly"})";
    const editor::SetField edit{
        .Key = kMaterial,
        .Value = {.Type = scene::kSceneResourceKeyType, .Data = std::string(kValue)},
    };
    ASSERT_TRUE(session.Workspace()->Apply({.Document = kRoot, .Operations = {{.Document = kRoot, .Change = edit}}}));
    const auto missing = Resource(*session.AuthoringScene(), kDoor, scene::kSceneMaterialField);
    if (!missing)
    {
        FAIL() << "缺失产品必须保留作者身份";
    }
    EXPECT_EQ(missing->Asset.front(), std::byte{0x12});
    EXPECT_EQ(missing->Asset.back(), std::byte{0xef});
    EXPECT_EQ(missing->SubId, 17U);
    EXPECT_EQ(missing->Load, scene::ResourceLoad::kHard);
    EXPECT_EQ(missing->Location, scene::ResourceLocation::kExternal);
    EXPECT_EQ(editor::PreviewRoots(session.AuthoringScene()).size(), 2U);
    const auto document = session.Workspace()->Read(kRoot);
    ASSERT_TRUE(document);
    ASSERT_EQ(document->Overrides.size(), 1U);
    EXPECT_EQ(std::get<std::string>(document->Overrides.front().OriginalValue.Data), kValue);
}
} // namespace
} // namespace pg::asset_tools::test
