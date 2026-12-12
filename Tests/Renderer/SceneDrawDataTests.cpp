#include "Backends/ForgeSceneCapabilities.h"
#include "Error.h"
#include "FakeFrameBackend.h"
#include "NativeSurface.h"
#include "RenderScene.h"
#include "RendererTypes.h"
#include "SceneDrawData.h"

#include <Repo/Common_3/Graphics/ThirdParty/OpenSource/VulkanSDK/include/vulkan/vulkan_core.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
namespace
{
class SceneDrawFixture : public testing::Test
{
protected:
    void SetUp() override
    {
        RendererOpenDesc open;
        open.AssetFiles = {
            {"mesh", "Meshes/region/wall.bin"},
            {"red", "Textures/red.tex"},
            {"blue", "Textures/blue.tex"},
        };
        ASSERT_TRUE(Session.Open(std::move(open)));
        const auto scene = Session.CreateScene();
        ASSERT_TRUE(scene);
        Scene = *scene;
        Backend->Controls().MeshLayout = {
            .IndexCount = 9,
            .VertexCount = 9,
            .Ranges =
                {
                    {.FirstIndex = 0, .IndexCount = 3, .VertexOffset = 0},
                    {.FirstIndex = 3, .IndexCount = 3, .VertexOffset = 1},
                    {.FirstIndex = 6, .IndexCount = 3, .VertexOffset = 2},
                },
        };
    }
    // GoogleTest 派生用例共享当前会话及其脚本后端。
    // NOLINTBEGIN(cppcoreguidelines-non-private-member-variables-in-classes)
    FakeFrameBackend* Backend{};
    RendererSession Session = RendererSessionTestAccess::Make(Backend);
    SceneId Scene;
    // NOLINTEND(cppcoreguidelines-non-private-member-variables-in-classes)
};
using SceneDrawData = SceneDrawFixture;
TEST_F(SceneDrawData, SharedMeshExpandsEveryRangeWithItsOwnInstanceMaterialAndTransform)
{
    const auto mesh = Session.LoadMesh(Scene, "mesh");
    ASSERT_TRUE(mesh);
    std::vector<TextureId> textures;
    for (const auto* const key : {"red", "blue"})
    {
        const auto texture = Session.LoadTexture(Scene, key);
        ASSERT_TRUE(texture);
        textures.push_back(*texture);
        const auto material = Session.CreateMaterial(Scene, *texture);
        ASSERT_TRUE(material);
        InstanceDesc desc{.Mesh = *mesh, .Material = *material, .World = {}};
        desc.World.Elements.at(12) = key == std::string_view{"red"} ? 1.0F : 2.0F;
        ASSERT_TRUE(Session.AddInstance(Scene, desc));
    }
    const auto data = BuildSceneDrawData(RendererSessionTestAccess::Scenes(Session), Scene, {});
    ASSERT_TRUE(data);
    ASSERT_EQ(data->Records.size(), 6U);
    ASSERT_EQ(data->Materials.size(), 2U);
    EXPECT_EQ(data->Materials, textures);
    for (std::size_t i = 0; i < data->Records.size(); ++i)
    {
        const auto& record = data->Records.at(i);
        EXPECT_EQ(record.Mesh, *mesh);
        EXPECT_EQ(record.Range.FirstIndex, 3U * (i % 3U));
        EXPECT_EQ(record.Range.VertexOffset, i % 3U);
        EXPECT_EQ(record.MaterialIndex, i / 3U);
        EXPECT_EQ(record.World.Elements.at(12), i < 3 ? 1.0F : 2.0F);
    }
    EXPECT_EQ(Backend->Observations().MeshLoads, 1U);
    ASSERT_TRUE(Session.DestroyScene(Scene));
    EXPECT_EQ(Backend->Observations().MeshReleases, 1U);
    EXPECT_EQ(Backend->Observations().TextureReleases, 2U);
}

TEST_F(SceneDrawData, EmptySceneAndIndependentViews)
{
    const auto& store = RendererSessionTestAccess::Scenes(Session);
    RenderView view;
    view.WorldToClip.Elements.at(12) = 3.0F;
    const auto first = BuildSceneDrawData(store, Scene, view);
    ASSERT_TRUE(first);
    EXPECT_TRUE(first->Records.empty());
    EXPECT_TRUE(first->Materials.empty());
    EXPECT_EQ(first->View.WorldToClip.Elements, view.WorldToClip.Elements);
    view.WorldToClip.Elements.at(12) = std::numeric_limits<float>::quiet_NaN();
    const auto invalid = BuildSceneDrawData(store, Scene, view);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(GetRendererCause(invalid.error()), RendererError::kInvalidTransform);
    EXPECT_FALSE(BuildSceneDrawData(store, SceneId{}, {}));
}

TEST_F(SceneDrawData, TimingRevisionTracksChangesInSubmittedInstances)
{
    const auto mesh = Session.LoadMesh(Scene, "mesh");
    const auto texture = Session.LoadTexture(Scene, "red");
    ASSERT_TRUE(mesh);
    ASSERT_TRUE(texture);
    const auto material = Session.CreateMaterial(Scene, *texture);
    ASSERT_TRUE(material);
    const auto& store = RendererSessionTestAccess::Scenes(Session);
    const auto empty = BuildSceneDrawData(store, Scene, {});
    ASSERT_TRUE(empty);
    InstanceDesc desc{.Mesh = *mesh, .Material = *material, .World = {}};
    const auto instance = Session.AddInstance(Scene, desc);
    ASSERT_TRUE(instance);
    const auto initial = BuildSceneDrawData(store, Scene, {});
    ASSERT_TRUE(initial);
    EXPECT_EQ(initial->Scene, Scene);
    EXPECT_NE(initial->Revision, empty->Revision);
    ASSERT_TRUE(Session.UpdateInstance(Scene, *instance, desc));
    const auto unchanged = BuildSceneDrawData(store, Scene, {});
    ASSERT_TRUE(unchanged);
    EXPECT_EQ(unchanged->Revision, initial->Revision);
    desc.World.Elements.at(12) = 0.25F;
    ASSERT_TRUE(Session.UpdateInstance(Scene, *instance, desc));
    const auto moved = BuildSceneDrawData(store, Scene, {});
    ASSERT_TRUE(moved);
    EXPECT_NE(moved->Revision, initial->Revision);
    ASSERT_TRUE(Session.RemoveInstance(Scene, *instance));
    const auto removed = BuildSceneDrawData(store, Scene, {});
    ASSERT_TRUE(removed);
    EXPECT_NE(removed->Revision, moved->Revision);
}

TEST_F(SceneDrawData, BatchEncodingBoundary)
{
    auto& layout = Backend->Controls().MeshLayout;
    layout.IndexCount = 3;
    layout.Ranges = {{.FirstIndex = 0, .IndexCount = 3, .VertexOffset = 0}};
    const auto mesh = Session.LoadMesh(Scene, "mesh");
    const auto texture = Session.LoadTexture(Scene, "red");
    ASSERT_TRUE(mesh && texture);
    const auto material = Session.CreateMaterial(Scene, *texture);
    ASSERT_TRUE(material);
    const InstanceDesc desc{.Mesh = *mesh, .Material = *material, .World = {}};
    for (unsigned i = 0; i < 256; ++i)
    {
        ASSERT_TRUE(Session.AddInstance(Scene, desc));
    }
    const auto& store = RendererSessionTestAccess::Scenes(Session);
    const auto maximum = BuildSceneDrawData(store, Scene, {});
    ASSERT_TRUE(maximum);
    EXPECT_EQ(maximum->Records.size(), 256U);
    ASSERT_TRUE(Session.AddInstance(Scene, desc));
    EXPECT_FALSE(BuildSceneDrawData(store, Scene, {}));
}

TEST_F(SceneDrawData, TriangleEncodingIsLocalToEachRangeInTheIndexBuffer)
{
    constexpr unsigned kMaximumIndices = 3U * kSceneTriangleCapacity;
    auto& layout = Backend->Controls().MeshLayout;
    layout.IndexCount = kMaximumIndices + 3;
    layout.Ranges = {
        {.FirstIndex = 0, .IndexCount = kMaximumIndices},
        {.FirstIndex = kMaximumIndices, .IndexCount = 3},
    };
    ASSERT_TRUE(Session.LoadMesh(Scene, "mesh"));
    layout.Ranges.front().IndexCount += 3;
    EXPECT_FALSE(Session.LoadMesh(Scene, "mesh"));
    layout.Ranges.front().IndexCount -= 3;
    layout.Ranges.back().FirstIndex += 3;
    EXPECT_FALSE(Session.LoadMesh(Scene, "mesh"));
}

TEST(SceneCapabilities, VulkanStorageDescriptorLimitReportsRequiredAndAvailableCounts)
{
    constexpr unsigned kStorageDescriptors = (3U * kSceneBatchCapacity) + 2U;
    constexpr unsigned kFilterBytes = 65536;
    VkPhysicalDeviceLimits limits{};
    limits.maxPerStageDescriptorStorageBuffers = kStorageDescriptors;
    limits.maxDescriptorSetStorageBuffers = kStorageDescriptors;
    limits.maxPerStageDescriptorSampledImages = kSceneBatchCapacity;
    limits.maxDescriptorSetSampledImages = kSceneBatchCapacity;
    limits.maxUniformBufferRange = kFilterBytes;
    limits.maxComputeWorkGroupInvocations = kSceneFilterGroupSize;
    limits.maxComputeWorkGroupSize[0] = kSceneFilterGroupSize;
    limits.maxPerStageResources = kStorageDescriptors + kSceneBatchCapacity + 2;
    ASSERT_TRUE(RequireVulkanSceneLimits("Vulkan", limits, kFilterBytes));
    --limits.maxDescriptorSetStorageBuffers;
    testing::internal::CaptureStderr();
    const auto unsupported = RequireVulkanSceneLimits("Vulkan", limits, kFilterBytes);
    const auto diagnostic = testing::internal::GetCapturedStderr();
    ASSERT_FALSE(unsupported);
    EXPECT_EQ(GetRendererCause(unsupported.error()), RendererError::kPresentationUnavailable);
    EXPECT_EQ(GetRendererStage(unsupported.error()), RendererStage::kSubmit);
    EXPECT_TRUE(diagnostic.contains("Vulkan: maxDescriptorSetStorageBuffers required=770 actual=769"));
}

void ExpectSceneSizeFailure(const auto& check, std::string_view expected)
{
    testing::internal::CaptureStderr();
    const auto rejected = check();
    const auto diagnostic = testing::internal::GetCapturedStderr();
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error(), MakeRendererError(RendererStage::kSubmit, RendererError::kInvalidVertex));
    EXPECT_TRUE(diagnostic.contains(expected)) << diagnostic;
    EXPECT_EQ(std::ranges::count(diagnostic, '\n'), 1);
}

TEST(SceneCapabilities, FrameExtentAndEncodedBufferBounds)
{
    constexpr auto kMaxPixels = std::numeric_limits<std::uint32_t>::max() / 8U;
    constexpr auto kMaxWords = (std::numeric_limits<std::uint32_t>::max() / 4U) - 1U;
    EXPECT_TRUE(CheckSceneFrameSize("D3D12", kMaxPixels, kMaxWords));
    ExpectSceneSizeFailure([] { return CheckSceneFrameSize("D3D12", 0, 1); },
                           "D3D12: nonempty render target (pixels) required=1 actual=0");
    ExpectSceneSizeFailure([] { return CheckSceneFrameSize("D3D12", kMaxPixels + 1U, 1); },
                           "D3D12: 32-bit visibility buffer (pixels) required=536870912 actual=536870911");
    ExpectSceneSizeFailure([] { return CheckSceneFrameSize("D3D12", 1, kMaxWords + 1U); },
                           "D3D12: 32-bit bin buffer (words) required=1073741823 actual=1073741822");
}

TEST(SceneCapabilities, VulkanFrameAndMeshStorageRangesReportFirstOversizedResource)
{
    EXPECT_TRUE(CheckSceneFrameSize("Vulkan", 2, 3, 16));
    ExpectSceneSizeFailure([] { return CheckSceneFrameSize("Vulkan", 2, 3, 15); },
                           "Vulkan: maxStorageBufferRange (visibility bytes) required=16 actual=15");
    ExpectSceneSizeFailure([] { return CheckSceneFrameSize("Vulkan", 1, 3, 15); },
                           "Vulkan: maxStorageBufferRange (bin bytes) required=16 actual=15");

    constexpr auto kMaxRange = std::numeric_limits<std::uint32_t>::max();
    constexpr auto kOversized = std::uint64_t{kMaxRange} + 1;
    EXPECT_TRUE(CheckVulkanMeshStorageRange("Vulkan", kMaxRange, kMaxRange, kMaxRange, kMaxRange));
    ExpectSceneSizeFailure([] { return CheckVulkanMeshStorageRange("Vulkan", kMaxRange, kOversized, kOversized, 4); },
                           "Vulkan: maxStorageBufferRange (mesh index bytes) required=4294967296 actual=4294967295");
    ExpectSceneSizeFailure([] { return CheckVulkanMeshStorageRange("Vulkan", kMaxRange, 4, kOversized, 4); },
                           "Vulkan: maxStorageBufferRange (mesh position bytes) required=4294967296 actual=4294967295");
    ExpectSceneSizeFailure([] { return CheckVulkanMeshStorageRange("Vulkan", kMaxRange, 4, 4, kOversized); },
                           "Vulkan: maxStorageBufferRange (mesh UV bytes) required=4294967296 actual=4294967295");
}

TEST_F(SceneDrawData, DeviceLossDuringCommandFenceWaitStopsBeforePreparationAndAcquire)
{
    const auto mesh = Session.LoadMesh(Scene, "mesh");
    const auto texture = Session.LoadTexture(Scene, "red");
    ASSERT_TRUE(mesh && texture);
    const auto material = Session.CreateMaterial(Scene, *texture);
    ASSERT_TRUE(material);
    ASSERT_TRUE(Session.AddInstance(Scene, {.Mesh = *mesh, .Material = *material, .World = {}}));
    ASSERT_TRUE(Session.Attach(SurfaceId{1}, NativeSurface{WaylandSurface{}}, {.Width = 64, .Height = 64}));
    constexpr NativeErrorCode kNative{.Source = NativeErrorSourceId{7}, .Value = -4};
    Backend->Controls().LostDuringCommandWait = kNative;
    const RenderView view;
    const auto frame = Session.PresentScene(Scene, view, {});
    ASSERT_FALSE(frame);
    EXPECT_EQ(frame.error(), MakeRendererError(RendererStage::kSubmit, RendererError::kDeviceLost, kNative));
    EXPECT_EQ(Session.DeviceLostError(), frame.error());
    const auto& history = Backend->Observations();
    EXPECT_EQ(history.SubmitHealthChecks, 2U);
    EXPECT_EQ(std::ranges::count(history.Events, BackendCall::kWaitCommandFence, &BackendEvent::Call), 1);
    for (const auto call :
         {BackendCall::kPrepareTriangle, BackendCall::kAcquire, BackendCall::kSubmit, BackendCall::kPresent})
    {
        EXPECT_EQ(std::ranges::count(history.Events, call, &BackendEvent::Call), 0);
    }
}

TEST_F(SceneDrawData, FilterCapacityCountsPartialGroupsForEachRange)
{
    auto& layout = Backend->Controls().MeshLayout;
    // 四个大范围各留下一个空闲线程，小范围仍需要完整的新组。
    layout.IndexCount = 3U * ((1U << 22U) - 1U);
    layout.Ranges = {{.FirstIndex = 0, .IndexCount = layout.IndexCount, .VertexOffset = 0}};
    const auto big = Session.LoadMesh(Scene, "mesh");
    layout.IndexCount = 3;
    layout.Ranges.front().IndexCount = 3;
    const auto small = Session.LoadMesh(Scene, "mesh");
    const auto texture = Session.LoadTexture(Scene, "red");
    ASSERT_TRUE(big && small && texture);
    const auto material = Session.CreateMaterial(Scene, *texture);
    ASSERT_TRUE(material);
    InstanceDesc desc{.Mesh = *big, .Material = *material, .World = {}};
    for (unsigned i = 0; i < 4; ++i)
    {
        ASSERT_TRUE(Session.AddInstance(Scene, desc));
    }
    const auto& store = RendererSessionTestAccess::Scenes(Session);
    ASSERT_TRUE(BuildSceneDrawData(store, Scene, {}));
    desc.Mesh = *small;
    ASSERT_TRUE(Session.AddInstance(Scene, desc));
    EXPECT_FALSE(BuildSceneDrawData(store, Scene, {}));
}

TEST_F(SceneDrawData, InvalidRangeMissingMemberAndFailedUploadRollBack)
{
    EXPECT_FALSE(Session.LoadMesh(Scene, "absent"));
    EXPECT_FALSE(Session.LoadTexture(Scene, "mesh"));
    EXPECT_EQ(Backend->Observations().MeshLoads, 0U);
    Backend->Controls().MeshLayout.Ranges.front().IndexCount = 12;
    EXPECT_FALSE(Session.LoadMesh(Scene, "mesh"));
    EXPECT_EQ(Backend->Observations().MeshReleases, 1U);
    Backend->FailNext(RendererStage::kScene, RendererError::kAssetUploadFailed,
                      NativeErrorCode{.Source = NativeErrorSourceId{1}, .Value = 19});
    const auto failed = Session.LoadTexture(Scene, "red");
    ASSERT_FALSE(failed);
    EXPECT_EQ(GetRendererCause(failed.error()), RendererError::kAssetUploadFailed);
    EXPECT_EQ(Backend->Observations().TextureReleases, 1U);
    Backend->FailNext(RendererStage::kScene, RendererError::kAssetUploadFailed,
                      NativeErrorCode{.Source = NativeErrorSourceId{1}, .Value = 20});
    const auto meshFailure = Session.LoadMesh(Scene, "mesh");
    ASSERT_FALSE(meshFailure);
    EXPECT_EQ(GetRendererCause(meshFailure.error()), RendererError::kAssetUploadFailed);
    EXPECT_EQ(Backend->Observations().MeshReleases, 2U);
    EXPECT_TRUE(Session.LoadTexture(Scene, "red"));
    ASSERT_TRUE(Session.DestroyScene(Scene));
    EXPECT_EQ(Backend->Observations().TextureReleases, 2U);
}
} // namespace
} // namespace pg::renderer::detail
