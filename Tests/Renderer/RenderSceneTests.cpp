#include "FakeFrameBackend.h"
#include "RenderSceneStore.h"

#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <gtest/gtest.h>

#include <concepts>
#include <limits>
#include <memory>
#include <thread>

namespace pg::renderer::detail
{
namespace
{
template <typename T>
void ExpectSceneError(const Result<T>& result, RendererError cause)
{
    ASSERT_FALSE(result);
    EXPECT_EQ(GetRendererStage(result.error()), RendererStage::kScene);
    EXPECT_EQ(GetRendererCause(result.error()), cause);
}

static_assert(!std::convertible_to<MeshId, TextureId> && !std::convertible_to<MeshId, MaterialId> &&
              !std::convertible_to<InstanceId, MaterialId>);

TEST(RenderSceneAssets, ChecksDomainMembers)
{
    RenderSceneStore store;
    ASSERT_TRUE(store.SetAssetFiles({{"legacy", "Meshes/legacy.bin"},
                                     {"mesh", "Domains/0/Meshes/cube.bin"},
                                     {"texture", "Domains/12/Textures/paint.tex"},
                                     {"leadingZero", "Domains/01/Meshes/cube.bin"},
                                     {"negative", "Domains/-1/Meshes/cube.bin"},
                                     {"escape", "Domains/0/Meshes/../Textures/paint.tex"},
                                     {"emptyOrdinal", "Domains//Meshes/cube.bin"},
                                     {"unrelated", "Assets/0/Meshes/cube.bin"}},
                                    "CompiledAssets", "Fixture"));
    ASSERT_NE(store.ResolveMember("legacy", "Meshes/"), nullptr);
    ASSERT_NE(store.ResolveMember("mesh", "Meshes/"), nullptr);
    ASSERT_NE(store.ResolveMember("texture", "Textures/"), nullptr);
    EXPECT_EQ(*store.ResolveMember("mesh", "Meshes/"), "Domains/0/Meshes/cube.bin");
    EXPECT_EQ(*store.ResolveMember("texture", "Textures/"), "Domains/12/Textures/paint.tex");
    EXPECT_EQ(store.ResolveMember("texture", "Meshes/"), nullptr);
    EXPECT_EQ(store.ResolveMember("leadingZero", "Meshes/"), nullptr);
    EXPECT_EQ(store.ResolveMember("negative", "Meshes/"), nullptr);
    EXPECT_EQ(store.ResolveMember("escape", "Meshes/"), nullptr);
    EXPECT_EQ(store.ResolveMember("emptyOrdinal", "Meshes/"), nullptr);
    EXPECT_EQ(store.ResolveMember("unrelated", "Meshes/"), nullptr);
}

class RenderSceneLifetime : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(Session.Open());
        const auto scene = Session.CreateScene();
        ASSERT_TRUE(scene);
        Scene = *scene;
        const auto mesh = Store.RegisterMesh(Scene, "floor.bin");
        const auto texture = Store.RegisterTexture(Scene, "stone.tex");
        ASSERT_TRUE(mesh);
        ASSERT_TRUE(texture);
        const auto material = Session.CreateMaterial(Scene, *texture);
        ASSERT_TRUE(material);
        Texture = *texture;
        Desc = {.Mesh = *mesh, .Material = *material, .World = {}};
        Desc.World.Elements.at(12) = 3.0F;
    }
    // GoogleTest 为每个 TEST_F 生成派生类，由用例直接使用其独占夹具。
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    RendererSession Session = RendererSessionTestAccess::Make(std::make_unique<FakeFrameBackend>());
    RenderSceneStore& Store = RendererSessionTestAccess::Scenes(Session);
    SceneId Scene;
    TextureId Texture;
    InstanceDesc Desc;
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)
};

TEST_F(RenderSceneLifetime, CloseInvalidatesSceneAndInstanceReferences)
{
    const auto instance = Session.AddInstance(Scene, Desc);
    ASSERT_TRUE(instance);
    ASSERT_TRUE(Session.Close());
    ASSERT_TRUE(Session.Open());
    const auto next = Session.CreateScene();
    ASSERT_TRUE(next);
    ExpectSceneError(Session.UpdateInstance(Scene, *instance, Desc), RendererError::kInvalidReference);
    ExpectSceneError(Session.CreateMaterial(*next, Texture), RendererError::kInvalidReference);
    ExpectSceneError(Session.DestroyScene(Scene), RendererError::kInvalidReference);
    EXPECT_TRUE(Session.DestroyScene(*next));
}

TEST_F(RenderSceneLifetime, FailedUpdatePreservesTransformAndReferences)
{
    const auto instance = Session.AddInstance(Scene, Desc);
    ASSERT_TRUE(instance);
    const auto mesh = Store.RegisterMesh(Scene, "wall.bin");
    ASSERT_TRUE(mesh);
    auto replacement = Desc;
    replacement.Mesh = *mesh;
    replacement.World.Elements.at(12) = 6.0F;
    replacement.Material = {};
    ExpectSceneError(Session.UpdateInstance(Scene, *instance, replacement), RendererError::kInvalidReference);
    replacement.Material = Desc.Material;
    replacement.World.Elements.at(2) = std::numeric_limits<float>::infinity();
    ExpectSceneError(Session.UpdateInstance(Scene, *instance, replacement), RendererError::kInvalidTransform);
    const auto* saved = Store.FindInstance(Scene, *instance);
    ASSERT_NE(saved, nullptr);
    EXPECT_EQ(saved->World.Elements, Desc.World.Elements);
    EXPECT_EQ(saved->Mesh, Desc.Mesh);
    EXPECT_EQ(saved->Material, Desc.Material);
    EXPECT_FALSE(Session.Release(Scene, Desc.Mesh));
    EXPECT_TRUE(Session.Release(Scene, *mesh));
}

TEST_F(RenderSceneLifetime, SharedDependenciesReleaseOnlyAfterLastUse)
{
    const auto first = Session.AddInstance(Scene, Desc);
    const auto second = Session.AddInstance(Scene, Desc);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    const auto mesh = Store.RegisterMesh(Scene, "other.bin");
    const auto material = Session.CreateMaterial(Scene, Texture);
    ASSERT_TRUE(mesh);
    ASSERT_TRUE(material);
    auto replacement = Desc;
    replacement.Mesh = *mesh;
    replacement.Material = *material;
    replacement.World.Elements.at(12) = -4.0F;
    ASSERT_TRUE(Session.UpdateInstance(Scene, *first, replacement));
    const auto* saved = Store.FindInstance(Scene, *first);
    ASSERT_NE(saved, nullptr);
    EXPECT_EQ(saved->World.Elements.at(12), -4.0F);
    EXPECT_EQ(saved->Mesh, *mesh);
    EXPECT_EQ(saved->Material, *material);
    ExpectSceneError(Session.Release(Scene, Desc.Mesh), RendererError::kBusy);
    ExpectSceneError(Session.Release(Scene, Desc.Material), RendererError::kBusy);
    ExpectSceneError(Session.Release(Scene, Texture), RendererError::kBusy);
    ASSERT_TRUE(Session.RemoveInstance(Scene, *second));
    EXPECT_TRUE(Session.Release(Scene, Desc.Mesh));
    EXPECT_TRUE(Session.Release(Scene, Desc.Material));
    ExpectSceneError(Session.Release(Scene, Texture), RendererError::kBusy);
    ASSERT_TRUE(Session.RemoveInstance(Scene, *first));
    EXPECT_TRUE(Session.Release(Scene, *mesh));
    EXPECT_TRUE(Session.Release(Scene, *material));
    EXPECT_TRUE(Session.Release(Scene, Texture));
}

TEST_F(RenderSceneLifetime, ReusedSlotsRejectExpiredReferences)
{
    const auto oldInstance = Session.AddInstance(Scene, Desc);
    ASSERT_TRUE(oldInstance);
    ASSERT_TRUE(Session.RemoveInstance(Scene, *oldInstance));
    const auto newInstance = Session.AddInstance(Scene, Desc);
    ASSERT_TRUE(newInstance);
    EXPECT_FALSE(Session.UpdateInstance(Scene, *oldInstance, Desc));
    EXPECT_FALSE(Session.RemoveInstance(Scene, *oldInstance));
    ASSERT_TRUE(Session.RemoveInstance(Scene, *newInstance));
    ASSERT_TRUE(Session.Release(Scene, Desc.Material));
    ASSERT_TRUE(Session.Release(Scene, Texture));
    ASSERT_TRUE(Session.Release(Scene, Desc.Mesh));
    const auto newMesh = Store.RegisterMesh(Scene, "floor.bin");
    const auto newTexture = Store.RegisterTexture(Scene, "stone.tex");
    ASSERT_TRUE(newMesh);
    ASSERT_TRUE(newTexture);
    const auto newMaterial = Session.CreateMaterial(Scene, *newTexture);
    ASSERT_TRUE(newMaterial);
    EXPECT_FALSE(Session.CreateMaterial(Scene, Texture));
    EXPECT_FALSE(Session.Release(Scene, Desc.Mesh));
    EXPECT_FALSE(Session.Release(Scene, Desc.Material));
    EXPECT_FALSE(Session.AddInstance(Scene, Desc));
    ASSERT_TRUE(Session.DestroyScene(Scene));
    const auto next = Session.CreateScene();
    ASSERT_TRUE(next);
    EXPECT_FALSE(Session.DestroyScene(Scene));
    EXPECT_TRUE(Session.DestroyScene(*next));
}

TEST_F(RenderSceneLifetime, IndependentScenesCanUseTheSameSource)
{
    const auto other = Session.CreateScene();
    ASSERT_TRUE(other);
    const auto mesh = Store.RegisterMesh(*other, "floor.bin");
    const auto texture = Store.RegisterTexture(*other, "stone.tex");
    ASSERT_TRUE(mesh);
    ASSERT_TRUE(texture);
    const auto material = Session.CreateMaterial(*other, *texture);
    ASSERT_TRUE(material);
    EXPECT_FALSE(Session.CreateMaterial(Scene, *texture));
    EXPECT_FALSE(Session.Release(Scene, *mesh));
    EXPECT_FALSE(Session.AddInstance(*other, Desc));
    const InstanceDesc otherDesc{.Mesh = *mesh, .Material = *material, .World = Desc.World};
    const auto instance = Session.AddInstance(*other, otherDesc);
    ASSERT_TRUE(instance);
    EXPECT_FALSE(Session.RemoveInstance(Scene, *instance));
    ASSERT_TRUE(Session.DestroyScene(Scene));
    EXPECT_TRUE(Session.UpdateInstance(*other, *instance, otherDesc));
    EXPECT_TRUE(Session.DestroyScene(*other));
}

TEST_F(RenderSceneLifetime, SceneOperationsRequireSessionThread)
{
    std::jthread other(
        [&]
        {
            const auto result = Session.DestroyScene(Scene);
            ASSERT_FALSE(result);
            EXPECT_EQ(GetRendererCause(result.error()), RendererError::kWrongThread);
        });
    other.join();
    EXPECT_TRUE(Session.DestroyScene(Scene));
}

TEST_F(RenderSceneLifetime, DestroyedSessionReferencesCannotAliasLiveScenes)
{
    ASSERT_TRUE(Session.Close());
    SceneId expired;
    {
        auto temporary = RendererSessionTestAccess::Make(std::make_unique<FakeFrameBackend>());
        ASSERT_TRUE(temporary.Open());
        const auto scene = temporary.CreateScene();
        ASSERT_TRUE(scene);
        expired = *scene;
        ExpectSceneError(temporary.DestroyScene(Scene), RendererError::kInvalidReference);
    }
    ASSERT_TRUE(Session.Open());
    ExpectSceneError(Session.DestroyScene(expired), RendererError::kInvalidReference);
    ExpectSceneError(Session.DestroyScene(Scene), RendererError::kInvalidReference);
}
} // namespace
} // namespace pg::renderer::detail
