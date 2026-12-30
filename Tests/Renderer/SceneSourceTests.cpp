#include "FakeFrameBackend.h"
#include "RenderSceneStore.h"
#include <Error.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <SceneResourceSource.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <span>
#include <utility>

namespace pg::renderer::detail
{
namespace
{
// 所有流都从奇地址开始，16 位索引后的位置也未按 float 对齐。
MeshInput Mesh(unsigned stride = 2)
{
    const auto data = std::make_shared<std::array<std::byte, 1 + 60 + 36 + 36 + 12>>();

    for (std::size_t i = 0; i < 3; ++i)
    {
        const auto offset = 1 + (i * 20);
        data->at(offset) = std::byte{3};
        data->at(offset + 4) = std::byte{1};
        data->at(offset + 8) = static_cast<std::byte>(i * 3U);
    }
    for (std::size_t i = 0; i < 9; ++i)
    {
        data->at(61 + (i * stride)) = static_cast<std::byte>(i % 3);
    }
    const auto bytes = std::span(*data).subspan(1);
    const auto offset = 60 + (std::size_t{9} * stride);
    return {
        .Draws = bytes.first(60),
        .Indices = bytes.subspan(60, std::size_t{9} * stride),
        .Positions = bytes.subspan(offset, 36),
        .Texcoords = bytes.subspan(offset + 36, 12),
        .DrawCount = 3,
        .IndexCount = 9,
        .IndexStride = stride,
        .VertexCount = 3,
        .Pin = data,
    };
}

TextureInput Row()
{
    const auto data = std::make_shared<std::array<std::byte, 32>>();
    return {.Width = 8, .Height = 1, .Pixels = *data, .Pin = data};
}

struct SceneSource : testing::Test
{
    FakeFrameBackend* Backend{};
    RendererSession Session = RendererSessionTestAccess::Make(Backend);
    SceneId Scene;

protected:
    void SetUp() override
    {
        ASSERT_TRUE(Session.Open({.AssetFiles = {{"mesh", "Meshes/a.bin"}, {"texture", "Textures/a.tex"}}}));
        const auto scene = Session.CreateScene();
        ASSERT_TRUE(scene);
        Scene = *scene;
    }
    void TearDown() override { EXPECT_TRUE(Session.Close()); }
};

TEST_F(SceneSource, UnalignedThreeDraws)
{
    for (const auto stride : {2U, 4U})
    {
        const auto mesh = Session.LoadMesh(Scene, Mesh(stride), {[stride] { return Mesh(stride); }});
        ASSERT_TRUE(mesh);
        const auto& layout = Backend->MeshLayout(*mesh);
        ASSERT_EQ(layout.Ranges.size(), 3U);
        EXPECT_EQ(layout.Ranges.back().FirstIndex, 6U);
        EXPECT_EQ(layout.IndexCount, 9U);
        EXPECT_EQ(layout.VertexCount, 3U);
    }
    EXPECT_EQ(Backend->Observations().MemoryMeshUploads.size(), 2U);
}

TEST_F(SceneSource, SingleRowSrgb)
{
    auto row = Row();
    const std::weak_ptr<const void> pin = row.Pin;
    ASSERT_TRUE(Session.LoadTexture(Scene, std::move(row), {Row}));
    EXPECT_EQ(Backend->Observations().TextureHeight, 1U);
    EXPECT_EQ(Backend->Observations().TextureWidth, 8U);
    // 同步后端离开入口时宿主已领取完成通知，无窗口调用也可释放输入。
    EXPECT_TRUE(pin.expired());
}

TEST_F(SceneSource, NoFileFallback)
{
    const renderer::SceneSource<MeshInput> source{[] { return Mesh(); }};
    auto mesh = Mesh();
    mesh.Positions = mesh.Positions.first(35);
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    mesh = Mesh();
    mesh.IndexStride = 3;
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    mesh = Mesh();
    mesh.Pin.reset();
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    mesh = Mesh();
    std::array<std::byte, 18> badIndices{};
    badIndices.back() = std::byte{1};
    mesh.Indices = badIndices;
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    EXPECT_FALSE(Session.LoadMesh(Scene, Mesh(), {}));
    mesh = Mesh();
    std::array<std::uint32_t, 15> draws{3, 1, 0, 0, 0, 3, 1, 3, 0, 0, 3, 1, 9, 0, 0};
    mesh.Draws = std::as_bytes(std::span(draws));
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    draws.at(12) = 6;
    draws.at(10) = std::numeric_limits<std::uint32_t>::max();
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    mesh = Mesh();
    const std::array<std::uint16_t, 6> badUv{0x7c00};
    mesh.Texcoords = std::as_bytes(std::span(badUv));
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    mesh = Mesh();
    const std::array<float, 9> badPosition{std::numeric_limits<float>::infinity()};
    mesh.Positions = std::as_bytes(std::span(badPosition));
    EXPECT_FALSE(Session.LoadMesh(Scene, mesh, source));
    auto row = Row();
    row.Pixels = row.Pixels.first(31);
    EXPECT_FALSE(Session.LoadTexture(Scene, row, {Row}));
    row.Width = std::numeric_limits<std::uint32_t>::max();
    row.Height = row.Width;
    EXPECT_FALSE(Session.LoadTexture(Scene, row, {Row}));
    const auto& history = Backend->Observations();
    EXPECT_EQ(history.MemoryMeshUploads.size() + history.MemoryTextureUploads.size(), 0U);
    EXPECT_EQ(history.MeshLoads + history.TextureLoads, 0U);
}

TEST_F(SceneSource, FileAndMemoryPublishOnlyReadySlots)
{
    const auto file = Session.LoadTexture(Scene, "texture");
    ASSERT_TRUE(file);
    const auto* records = RendererSessionTestAccess::Scenes(Session).Find(Scene);
    ASSERT_NE(records, nullptr);
    EXPECT_EQ(records->Textures.Find(file->Key)->State, ResourceState::kReady);
    Backend->FailNext(RendererStage::kScene, RendererError::kAssetUploadFailed,
                      {.Source = NativeErrorSourceId{81}, .Value = -1});
    EXPECT_FALSE(Session.LoadTexture(Scene, Row(), {Row}));
    unsigned visible{};
    records->Textures.Visit([&](RenderSlot, const SceneTexture&) { ++visible; });
    EXPECT_EQ(visible, 1U);
    const auto texture = Session.LoadTexture(Scene, Row(), {Row});
    ASSERT_TRUE(texture);
    EXPECT_EQ(records->Textures.Find(texture->Key)->State, ResourceState::kReady);
}

TEST_F(SceneSource, FileReleasesCollectWithoutPresent)
{
    auto& script = Backend->Controls();
    script.MeshLayout = {.IndexCount = 3, .VertexCount = 3, .Ranges = {{.IndexCount = 3}}};
    for (unsigned i = 0; i < 8; ++i)
    {
        script.MeshAllocation = std::make_shared<int>(1);
        script.TextureAllocation = std::make_shared<int>(2);
        const std::weak_ptr<const void> meshAllocation = script.MeshAllocation;
        const std::weak_ptr<const void> textureAllocation = script.TextureAllocation;
        const auto mesh = Session.LoadMesh(Scene, "mesh");
        const auto texture = Session.LoadTexture(Scene, "texture");
        ASSERT_TRUE(mesh && texture);
        ASSERT_FALSE(meshAllocation.expired());
        ASSERT_FALSE(textureAllocation.expired());
        if (i % 2 == 0)
        {
            ASSERT_TRUE(Session.Release(Scene, *mesh));
            ASSERT_TRUE(Session.Release(Scene, *texture));
        }
        else
        {
            ASSERT_TRUE(Session.RetireSceneResource(Scene, *mesh));
            ASSERT_TRUE(Session.RetireSceneResource(Scene, *texture));
        }
        EXPECT_TRUE(meshAllocation.expired());
        EXPECT_TRUE(textureAllocation.expired());
    }
}

TEST_F(SceneSource, FileRollbackAndSceneDestructionCollectWithoutPresent)
{
    auto& script = Backend->Controls();
    script.TextureAllocation = std::make_shared<int>(1);
    const std::weak_ptr<const void> rejected = script.TextureAllocation;
    script.FailTextureMember = "Textures/a.tex";
    EXPECT_FALSE(Session.LoadTexture(Scene, "texture"));
    EXPECT_TRUE(rejected.expired());

    script.FailTextureMember = {};
    script.TextureAllocation = std::make_shared<int>(2);
    const std::weak_ptr<const void> loaded = script.TextureAllocation;
    ASSERT_TRUE(Session.LoadTexture(Scene, "texture"));
    ASSERT_FALSE(loaded.expired());
    ASSERT_TRUE(Session.DestroyScene(Scene));
    EXPECT_TRUE(loaded.expired());
}

TEST_F(SceneSource, OldCandidateCannotPublishAfterReopen)
{
    const auto mesh = Session.LoadMesh(Scene, Mesh(), {[] { return Mesh(); }});
    ASSERT_TRUE(mesh);
    auto pending = Backend->PrepareMesh(*mesh, Mesh(4));
    ASSERT_TRUE(pending);
    EXPECT_NE((*pending)->Layout(), nullptr);
    EXPECT_EQ(Backend->Observations().MemoryMeshUploads.size(), 1U);
    ASSERT_TRUE(Session.Reopen({}));
    EXPECT_EQ((*pending)->Layout(), nullptr);
    (*pending)->Commit();
    pending->reset();
    EXPECT_EQ(Backend->Observations().MemoryMeshUploads.size(), 2U);
    EXPECT_EQ(Backend->MeshLayout(*mesh).Ranges.size(), 3U);
}

TEST_F(SceneSource, FailedRecoveryKeepsLogicalReferences)
{
    bool fail = true;
    const auto mesh = Session.LoadMesh(Scene, Mesh(), {[] { return Mesh(); }});
    const auto texture = Session.LoadTexture(Scene, Row(),
                                             {
                                                 [&]
                                                 {
                                                     auto result = Row();
                                                     if (fail)
                                                     {
                                                         result.Pixels = {};
                                                     }
                                                     return result;
                                                 },
                                             });
    ASSERT_TRUE(mesh && texture);
    const auto material = Session.CreateMaterial(Scene, *texture);
    ASSERT_TRUE(material);
    const InstanceDesc desc{.Mesh = *mesh, .Material = *material, .World = {}};
    ASSERT_TRUE(Session.AddInstance(Scene, desc));
    ASSERT_TRUE(Session.AddInstance(Scene, desc));
    const auto* records = RendererSessionTestAccess::Scenes(Session).Find(Scene);
    ASSERT_NE(records, nullptr);
    EXPECT_FALSE(Session.Reopen({}));
    EXPECT_EQ(records->Meshes.Find(mesh->Key)->State, ResourceState::kFailed);
    EXPECT_EQ(records->Meshes.Find(mesh->Key)->Layout.Ranges.size(), 3U);
    EXPECT_EQ(Backend->Observations().MemoryMeshUploads.size(), 1U);
    ASSERT_TRUE(Session.RecoveryError());
    EXPECT_FALSE(Session.Release(Scene, *mesh));
    fail = false;
    const auto& history = Backend->Observations();
    const auto previous = history.MemoryMeshUploads.size();
    ASSERT_TRUE(Session.Reopen({}));
    EXPECT_FALSE(Session.RecoveryError());
    EXPECT_EQ(records->Meshes.Find(mesh->Key)->State, ResourceState::kReady);
    ASSERT_EQ(history.MemoryMeshUploads.size() - previous, 1U);
    EXPECT_EQ(history.MemoryMeshUploads.back(), *mesh);
    EXPECT_EQ(history.MemoryTextureUploads.back(), *texture);
    EXPECT_EQ(history.MeshLoads + history.TextureLoads, 0U);
}
} // namespace
} // namespace pg::renderer::detail
