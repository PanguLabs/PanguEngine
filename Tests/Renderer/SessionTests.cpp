#include "Backends/ForgeSceneResources.h"
#include "FakeFrameBackend.h"
#include "FrameBackend.h"
#include "NativeSurface.h"
#include "RenderSceneStore.h"

#include <PanguPlatform.h>

#if PG_PLATFORM_WINDOWS
#include "Backends/DxgiOverlayPresent.h"
#include <Common_3/Graphics/ThirdParty/OpenSource/Direct3d12Agility/include/d3d12sdklayers.h>
#include <winerror.h>
#include <winnt.h>
#endif

#include <Error.h>
#include <OverlayDraw.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneResourceSource.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace pg::renderer::detail
{
namespace
{
constexpr SurfaceId kIdA{17};
constexpr SurfaceId kIdB{18};
constexpr PixelSize kSize{.Width = 640, .Height = 480};
constexpr LinearColor kColor{.R = 0.05F, .G = 0.32F, .B = 0.58F, .A = 1.0F};
constexpr NativeErrorCode kNativeFault{.Source = NativeErrorSourceId{72}, .Value = -106};

// 两次挂接使用同一原生句柄值；假后端不解引用它。
const NativeSurface kWindow{WaylandSurface{}};

class SessionRig final
{
public:
    [[nodiscard]] FakeFrameBackend& Backend() const noexcept { return *Observer; }
    [[nodiscard]] RendererSession& Session() noexcept { return SessionValue; }

private:
    FakeFrameBackend* Observer{};
    RendererSession SessionValue = RendererSessionTestAccess::Make(Observer);
};

template <typename T>
void ExpectError(const Result<T>& result, RendererStage stage, RendererError cause,
                 std::optional<NativeErrorCode> native = std::nullopt)
{
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().Domain(), kRendererErrorDomain);
    EXPECT_EQ(GetRendererStage(result.error()), stage);
    EXPECT_EQ(GetRendererCause(result.error()), cause);
    EXPECT_EQ(result.error().Native(), native);
}

[[nodiscard]] auto Calls(const FakeFrameBackend& backend, BackendCall call)
{
    return std::ranges::count(backend.Observations().Events, call, &BackendEvent::Call);
}

TEST(Session, DeviceConstants)
{
    SessionRig rig;
    const auto& history = rig.Backend().Observations();
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open());
    ASSERT_EQ(history.ConstantPixels.size(), 2U);
    EXPECT_EQ(history.ConstantPixels.at(0), (std::array<unsigned char, 4>{0, 0, 0, 255}));
    EXPECT_EQ(history.ConstantPixels.at(1), (std::array<unsigned char, 4>{255, 255, 255, 255}));
    EXPECT_EQ(history.ZeroBuffer, 0U);
    EXPECT_EQ(history.DefaultSets, 1U);
    ASSERT_TRUE(session.Reopen({}));
    EXPECT_EQ(history.ConstantPixels.size(), 4U);
    EXPECT_EQ(history.DefaultSets, 1U);
    ASSERT_TRUE(session.Close());
    EXPECT_EQ(history.DefaultSets, 0U);
}

TEST(Session, DeviceConstantRollback)
{
    std::vector<unsigned> retired;
    struct Retire
    {
        std::vector<unsigned>* Retired;
        void operator()(unsigned* id) const noexcept { Retired->push_back(*id); }
    };
    using Allocation = std::unique_ptr<unsigned, Retire>;
    using Set = DeviceConstants<Allocation, Allocation, Allocation>;
    std::array<unsigned, 3> ids{1, 2, 3};
    std::size_t next{};
    const auto allocate = [&](auto) -> Result<Allocation>
    { return Allocation(&ids.at(next++), Retire{.Retired = &retired}); };
    const auto failed = Set::Create(
        allocate, allocate, [] -> Result<Allocation>
        { return std::unexpected(MakeRendererError(RendererStage::kOpen, RendererError::kAssetUploadFailed)); });
    ASSERT_FALSE(failed);
    EXPECT_EQ(retired, (std::vector<unsigned>{3, 2, 1}));
}

void ExpectBusyOpen(RendererSession& session)
{
    const auto opened = session.Open();
    ExpectError(opened, RendererStage::kOpen, RendererError::kBusy);
    if (opened)
    {
        EXPECT_TRUE(session.Close());
    }
}

TextureInput Pixel(std::byte value)
{
    const auto data = std::make_shared<std::array<std::byte, 4>>();
    data->front() = value;
    return {.Width = 1, .Height = 1, .Pixels = *data, .Pin = data};
}

TEST(Session, SceneChangeInvalidatesCompetingCandidate)
{
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open());
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto id = session.LoadTexture(*scene, Pixel(std::byte{1}), {[] { return Pixel(std::byte{1}); }});
    ASSERT_TRUE(id);
    const auto replace = [&](std::byte value)
    {
        const std::array textures{
            TextureChange{.Id = *id, .Upload = Pixel(value), .Source = {[value] { return Pixel(value); }}},
        };
        return session.PrepareSceneChange(
            {.Scene = *scene, .Meshes = {}, .Textures = textures, .Materials = {}, .Retire = {}});
    };
    const auto first = replace(std::byte{2});
    auto stale = replace(std::byte{3});
    ASSERT_TRUE(first && stale);
    ASSERT_TRUE((*first)->Validate());
    ASSERT_TRUE((*stale)->Validate());
    (*first)->Commit();
    EXPECT_FALSE((*stale)->Validate());
    stale->reset();
    EXPECT_EQ(rig.Backend().TextureContent(*id).front(), 2);
    ASSERT_TRUE(session.Reopen({}));
    EXPECT_EQ(rig.Backend().TextureContent(*id).front(), 2);
    ASSERT_TRUE(session.Close());
}

TEST(Session, SceneChangeRejectsStaleSource)
{
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open());
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto id = session.LoadTexture(*scene, Pixel(std::byte{1}), {[] { return Pixel(std::byte{1}); }});
    ASSERT_TRUE(id);
    const auto migrate = [&](std::byte value)
    {
        const std::array textures{
            TextureChange{.Id = *id, .Upload = std::nullopt, .Source = {[value] { return Pixel(value); }}},
        };
        return session.PrepareSceneChange(
            {.Scene = *scene, .Meshes = {}, .Textures = textures, .Materials = {}, .Retire = {}});
    };
    const auto first = migrate(std::byte{2});
    const auto stale = migrate(std::byte{3});
    ASSERT_TRUE(first && stale);
    ASSERT_TRUE((*first)->Validate());
    (*first)->Commit();
    EXPECT_FALSE((*stale)->Validate());
    EXPECT_EQ(rig.Backend().TextureContent(*id).front(), 1);
    ASSERT_TRUE(session.Reopen({}));
    EXPECT_EQ(rig.Backend().TextureContent(*id).front(), 2);
    ASSERT_TRUE(session.Close());
}

TEST(Session, ReservedTextureRemainsHiddenUntilCommit)
{
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open());
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto original = session.LoadTexture(*scene, Pixel(std::byte{1}), {[] { return Pixel(std::byte{1}); }});
    ASSERT_TRUE(original);
    const auto material = session.CreateMaterial(*scene, *original);
    ASSERT_TRUE(material);
    const auto& records = *RendererSessionTestAccess::Scenes(session).Find(*scene);
    const auto revision = records.DrawRevision;
    constexpr TextureId kNewTexture{};
    const std::array textures{
        TextureChange{.Id = kNewTexture, .Upload = Pixel(std::byte{2}), .Source = {[] { return Pixel(std::byte{2}); }}},
    };
    const std::array bindings{MaterialChange{.Id = *material, .TextureIndex = 0}};
    const std::array retire{*original};
    const SceneChangeDesc desc{
        .Scene = *scene,
        .Meshes = {},
        .Textures = textures,
        .Materials = bindings,
        .Retire = retire,
    };
    auto aborted = session.PrepareSceneChange(desc);
    ASSERT_TRUE(aborted);
    const auto hidden = (*aborted)->TextureIds().front();
    EXPECT_FALSE(session.CreateMaterial(*scene, hidden));
    EXPECT_EQ(records.Materials.Find(material->Key)->Texture, *original);
    aborted->reset();
    EXPECT_EQ(records.DrawRevision, revision);
    const auto change = session.PrepareSceneChange(desc);
    ASSERT_TRUE(change);
    const auto next = (*change)->TextureIds().front();
    EXPECT_NE(hidden, next);
    ASSERT_TRUE((*change)->Validate());
    (*change)->Commit();
    EXPECT_GT(records.DrawRevision, revision);
    EXPECT_EQ(records.Materials.Find(material->Key)->Texture, next);
    EXPECT_EQ(records.Textures.Find(original->Key), nullptr);
    EXPECT_EQ(records.Textures.Find(next.Key)->Users, 1U);
    ASSERT_TRUE(session.Close());
}

TEST(Session, BusyAndRollback)
{
    BackendGate opening;
    BackendGate rollback;
    SessionRig first;
    SessionRig second;
    first.Backend().Controls().OpenGate = &opening;
    first.Backend().Controls().CloseGate = &rollback;
    first.Backend().FailNext(RendererStage::kOpen, RendererError::kNoDevice, kNativeFault);
    Status firstResult;
    std::jthread owner([&] { firstResult = first.Session().Open(); });

    EXPECT_TRUE(opening.Entered.try_acquire_for(BackendGate::kDeadline));
    ExpectBusyOpen(second.Session());
    opening.Resume.release();
    EXPECT_TRUE(rollback.Entered.try_acquire_for(BackendGate::kDeadline));
    ExpectBusyOpen(second.Session());
    rollback.Resume.release();
    owner.join();

    ExpectError(firstResult, RendererStage::kOpen, RendererError::kNoDevice, kNativeFault);
    EXPECT_EQ(Calls(first.Backend(), BackendCall::kClose), 1);
    EXPECT_EQ(Calls(second.Backend(), BackendCall::kOpen), 0);
    ASSERT_TRUE(second.Session().Open());
    ExpectBusyOpen(first.Session());
    EXPECT_TRUE(second.Session().Close());
    EXPECT_TRUE(second.Session().Close());
    EXPECT_EQ(Calls(second.Backend(), BackendCall::kClose), 1);
}

TEST(Session, InvalidSceneRejectsBeforeAcquireAndEmptyScenePresents)
{
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    const RenderView view{.WorldToClip = {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    const SceneId missing{};
    ExpectError(session.PresentScene(missing, view, kColor), RendererStage::kScene, RendererError::kInvalidReference);
    EXPECT_EQ(Calls(rig.Backend(), BackendCall::kAcquire), 0);
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    EXPECT_EQ(session.PresentScene(*scene, view, kColor), FrameResult::kPresentRequested);
    EXPECT_EQ(Calls(rig.Backend(), BackendCall::kPresent), 1);
}

constexpr RenderView kOverlayView{.WorldToClip = {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
constexpr std::array<OverlayVertex, 4> kOverlayVertices{};
constexpr std::array<std::uint32_t, 4> kOverlayIndices{1000, 0, 1, 2};
constexpr std::array<std::byte, 16> kAtlasPixels{};

[[nodiscard]] OverlayAtlasUpdate CreateOverlayAtlas(OverlayTextureId id)
{
    return {
        .Kind = OverlayAtlasUpdateKind::kCreate,
        .Texture = id,
        .Region = {.X = 0, .Y = 0, .Width = 2, .Height = 2},
        .RowPitch = 8,
        .Pixels = kAtlasPixels,
    };
}

[[nodiscard]] OverlayRange MakeOverlayRange(OverlayTextureId id)
{
    return {
        .FirstIndex = 1,
        .IndexCount = 3,
        .BaseVertex = 1,
        .Clip = {.X = 630, .Y = 470, .Width = 20, .Height = 20},
        .Texture = id,
    };
}

TEST(OverlayFrame, DrawOrder)
{
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open({.AssetFiles = {{"mesh", "Meshes/mesh.bin"}, {"texture", "Textures/texture.tex"}}}));
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    rig.Backend().Controls().MeshLayout = {.IndexCount = 3, .VertexCount = 3, .Ranges = {{.IndexCount = 3}}};
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto mesh = session.LoadMesh(*scene, "mesh");
    const auto texture = session.LoadTexture(*scene, "texture");
    ASSERT_TRUE(mesh);
    ASSERT_TRUE(texture);
    const auto material = session.CreateMaterial(*scene, *texture);
    ASSERT_TRUE(material);
    ASSERT_TRUE(session.AddInstance(*scene, {.Mesh = *mesh, .Material = *material, .World = kOverlayView.WorldToClip}));

    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    const std::array updates{CreateOverlayAtlas(atlas)};
    const auto range = MakeOverlayRange(atlas);
    auto emptyClip = range;
    emptyClip.Clip.Width = 0;
    const std::array ranges{range, emptyClip};
    const OverlayDraw overlay{
        .Vertices = kOverlayVertices, .Indices = kOverlayIndices, .Ranges = ranges, .AtlasUpdates = updates};
    const auto& backend = rig.Backend();
    ASSERT_EQ(session.PresentOverlay(*scene, kOverlayView, kColor, overlay), FrameResult::kPresentRequested);
    const auto presentCount = Calls(backend, BackendCall::kPresent);
    EXPECT_EQ(presentCount, 1U);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 1);
    const auto& events = backend.Observations().Events;
    const auto sceneDraw = std::ranges::find(events, BackendCall::kDrawScene, &BackendEvent::Call);
    const auto uiDraw = std::ranges::find(events, BackendCall::kDrawOverlay, &BackendEvent::Call);
    const auto present = std::ranges::find(events, BackendCall::kPresent, &BackendEvent::Call);
    EXPECT_LT(sceneDraw, uiDraw);
    EXPECT_LT(uiDraw, present);
    const auto& recorded = backend.Observations().LastOverlayRanges;
    ASSERT_EQ(recorded.size(), 1U);
    EXPECT_EQ(recorded.front().FirstIndex, 1U);
    EXPECT_EQ(recorded.front().BaseVertex, 1U);
    EXPECT_EQ(recorded.front().Clip.Width, 10U);
    EXPECT_EQ(recorded.front().Clip.Height, 10U);

    ASSERT_TRUE(session.SetSceneSyncComplete(*scene, false));
    auto draw = overlay;
    draw.AtlasUpdates = {};
    auto invalidRange = range;
    invalidRange.FirstIndex = 0;
    draw.Ranges = std::span{&invalidRange, 1};
    ExpectError(session.PresentOverlay(*scene, kOverlayView, kColor, draw), RendererStage::kSubmit,
                RendererError::kInvalidVertex);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 1);
    draw.Ranges = ranges;
    ASSERT_EQ(session.PresentOverlay(*scene, kOverlayView, kColor, draw), FrameResult::kPresentRequested);
    ASSERT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kPresentRequested);
    EXPECT_EQ(Calls(backend, BackendCall::kDrawScene), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kDrawOverlay), 3);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 3);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 3);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 3);
    EXPECT_EQ(Calls(backend, BackendCall::kWaitCommandFence), 3);
    const auto lastWait = std::ranges::find_last(events, BackendCall::kWaitCommandFence, &BackendEvent::Call);
    ASSERT_FALSE(lastWait.empty());
    EXPECT_EQ(lastWait.begin()->SubmittedFrame, 2U);
}

TEST(OverlayFrame, AtlasUpdateAndReopen)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    const OverlayTextureId other{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 2};
    const std::array creation{CreateOverlayAtlas(atlas), CreateOverlayAtlas(other)};
    const std::array ranges{MakeOverlayRange(atlas), MakeOverlayRange(other)};
    OverlayDraw draw{
        .Vertices = kOverlayVertices, .Indices = kOverlayIndices, .Ranges = ranges, .AtlasUpdates = creation};
    backend.Controls().NextAcquire = AcquireResult::kSkipped;
    EXPECT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kSkipped);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 0);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    backend.Controls().NextAcquire = AcquireResult::kReady;
    const auto revokeDuringSubmit = [&](SurfaceId id)
    {
        BackendGate submitting;
        backend.Controls().SubmitGate = &submitting;
        std::jthread revoke(
            [&]
            {
                if (submitting.Entered.try_acquire_for(BackendGate::kDeadline))
                {
                    session.RequestDetach(id);
                }
                submitting.Resume.release();
            });
        const auto result = session.PresentOverlay(std::nullopt, {}, kColor, draw);
        revoke.join();
        backend.Controls().SubmitGate = nullptr;
        EXPECT_EQ(result, FrameResult::kReattach);
    };
    revokeDuringSubmit(kIdA);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    ASSERT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kPresentRequested);

    std::array changes{
        OverlayAtlasUpdate{
            .Kind = OverlayAtlasUpdateKind::kUpdate,
            .Texture = atlas,
            .Region = {.X = 1, .Y = 0, .Width = 1, .Height = 2},
            .RowPitch = 12,
            .Pixels = kAtlasPixels,
        },
        OverlayAtlasUpdate{.Kind = OverlayAtlasUpdateKind::kDestroy, .Texture = other, .Region = {}, .Pixels = {}},
    };
    draw.Ranges = std::span(ranges).first(1);
    draw.AtlasUpdates = changes;
    changes.front().RowPitch = 13;
    const auto acquireCount = Calls(backend, BackendCall::kAcquire);
    ExpectError(session.PresentOverlay(std::nullopt, {}, kColor, draw), RendererStage::kSubmit,
                RendererError::kInvalidAsset);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), acquireCount);
    changes.front().RowPitch = 12;
    revokeDuringSubmit(kIdB);
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    ASSERT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kPresentRequested);
    draw.Ranges = ranges;
    draw.AtlasUpdates = {};
    ExpectError(session.PresentOverlay(std::nullopt, {}, kColor, draw), RendererStage::kSubmit,
                RendererError::kInvalidReference);

    ASSERT_TRUE(session.Reopen({}));
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    EXPECT_NE(session.OverlayDeviceGeneration(), atlas.DeviceGeneration);
    draw.Ranges = std::span(ranges).first(1);
    ExpectError(session.PresentOverlay(std::nullopt, {}, kColor, draw), RendererStage::kSubmit,
                RendererError::kInvalidReference);
    const OverlayTextureId replacement{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    const std::array recreate{CreateOverlayAtlas(replacement)};
    const std::array replacementRange{MakeOverlayRange(replacement)};
    draw.AtlasUpdates = recreate;
    draw.Ranges = replacementRange;
    ASSERT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kPresentRequested);

    draw.AtlasUpdates = {};
    backend.Controls().NextPresentError = MakeRendererError(RendererStage::kSubmit, RendererError::kNativeFailure);
    ExpectError(session.PresentOverlay(std::nullopt, {}, kColor, draw), RendererStage::kSubmit,
                RendererError::kNativeFailure);
    EXPECT_EQ(session.OverlayDeviceGeneration(), 0U);
}

TEST(OverlayFrame, RevocationBeforeAtlasPublicationDiscardsBatch)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    const std::array updates{CreateOverlayAtlas(atlas)};
    const std::array ranges{MakeOverlayRange(atlas)};
    OverlayDraw draw{
        .Vertices = kOverlayVertices, .Indices = kOverlayIndices, .Ranges = ranges, .AtlasUpdates = updates};
    BackendGate presenting;
    backend.Controls().PresentGate = &presenting;
    backend.Controls().NextPresent = PresentResult::kOverlayReadyToPublish;
    bool entered{};
    std::jthread revoke(
        [&]
        {
            entered = presenting.Entered.try_acquire_for(BackendGate::kDeadline);
            session.RequestDetach(kIdA);
            presenting.Resume.release();
        });

    const auto result = session.PresentOverlay(std::nullopt, {}, kColor, draw);
    revoke.join();
    backend.Controls().PresentGate = nullptr;
    ASSERT_TRUE(entered);
    EXPECT_TRUE(presenting.Resumed);
    EXPECT_EQ(result, FrameResult::kReattach);
    EXPECT_EQ(backend.Observations().OverlayPublications, 0U);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);

    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    backend.Controls().NextPresent = PresentResult::kOverlayReadyToPublish;
    EXPECT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kPresentRequested);
    EXPECT_EQ(backend.Observations().OverlayPublications, 1U);
    draw.AtlasUpdates = {};
    EXPECT_EQ(session.PresentOverlay(std::nullopt, {}, kColor, draw), FrameResult::kPresentRequested);
    EXPECT_EQ(backend.Observations().OverlayPublications, 1U);
    EXPECT_TRUE(session.Close());
}

TEST(OverlayFrame, DeviceLostWhileRetiringRevokedSubmission)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    const OverlayTextureId atlas{.DeviceGeneration = session.OverlayDeviceGeneration(), .Value = 1};
    const std::array updates{CreateOverlayAtlas(atlas)};
    OverlayDraw draw{};
    draw.AtlasUpdates = updates;
    BackendGate submitting;
    backend.Controls().SubmitGate = &submitting;
    backend.Controls().LostDuringRetire = kNativeFault;
    bool entered{};
    std::jthread revoke(
        [&]
        {
            entered = submitting.Entered.try_acquire_for(BackendGate::kDeadline);
            session.RequestDetach(kIdA);
            submitting.Resume.release();
        });

    const auto result = session.PresentOverlay(std::nullopt, {}, kColor, draw);
    revoke.join();
    backend.Controls().SubmitGate = nullptr;
    ASSERT_TRUE(entered);
    EXPECT_TRUE(submitting.Resumed);
    ExpectError(result, RendererStage::kDrain, RendererError::kDeviceLost, kNativeFault);
    EXPECT_EQ(session.DeviceLostError(),
              MakeRendererError(RendererStage::kDrain, RendererError::kDeviceLost, kNativeFault));
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    EXPECT_EQ(backend.Observations().OverlayPublications, 0U);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    ExpectError(session.Attach(kIdB, kWindow, kSize), RendererStage::kDrain, RendererError::kDeviceLost, kNativeFault);
    ExpectError(session.Reopen({}), RendererStage::kDrain, RendererError::kDeviceLost, kNativeFault);
    ExpectError(session.Close(), RendererStage::kDrain, RendererError::kDeviceLost, kNativeFault);
    ASSERT_TRUE(session.Open());
    EXPECT_NE(session.OverlayDeviceGeneration(), atlas.DeviceGeneration);
    EXPECT_TRUE(session.Attach(kIdB, kWindow, kSize));
    EXPECT_TRUE(session.Close());
}

#if PG_PLATFORM_WINDOWS
TEST(OverlayFrame, NativePresentFailureLeavesAtlasUnpublished)
{
    unsigned publications{};
    const auto publish = [&] noexcept { ++publications; };
    const auto invalid = CompleteDxgiOverlayPresent(DXGI_ERROR_INVALID_CALL, Status{}, publish);
    ExpectError(invalid, RendererStage::kSubmit, RendererError::kNativeFailure,
                NativeErrorCode{.Source = NativeErrorSourceId{0x68726573756c74ULL}, .Value = DXGI_ERROR_INVALID_CALL});
    EXPECT_EQ(publications, 0U);

    const auto removed = MakeRendererError(
        RendererStage::kSubmit, RendererError::kDeviceLost,
        NativeErrorCode{.Source = NativeErrorSourceId{0x68726573756c74ULL}, .Value = DXGI_ERROR_DEVICE_HUNG});
    const auto lost = CompleteDxgiOverlayPresent(DXGI_ERROR_DEVICE_REMOVED, Status{std::unexpected(removed)}, publish);
    ASSERT_FALSE(lost);
    EXPECT_EQ(lost.error(), removed);
    EXPECT_EQ(publications, 0U);

    EXPECT_TRUE(CompleteDxgiOverlayPresent(DXGI_STATUS_OCCLUDED, Status{}, publish));
    EXPECT_EQ(publications, 1U);
}

TEST(OverlayFrame, NativePresentDebugFilterBalancesSuccessfulPush)
{
    enum class Call : std::uint8_t
    {
        kPush,
        kPresent,
        kPop,
    };

    struct FilterQueue
    {
        std::vector<Call> Calls;
        HRESULT PushResult = S_OK;

        HRESULT PushStorageFilter(const D3D12_INFO_QUEUE_FILTER* filter) noexcept
        {
            Calls.push_back(Call::kPush);
            EXPECT_EQ(filter->DenyList.NumIDs, 1U);
            EXPECT_EQ(*filter->DenyList.pIDList, D3D12_MESSAGE_ID_RESOURCE_BARRIER_MISMATCHING_COMMAND_LIST_TYPE);
            return PushResult;
        }

        void PopStorageFilter() noexcept { Calls.push_back(Call::kPop); }
    };

    FilterQueue queue;
    const auto present = [&] noexcept
    {
        queue.Calls.push_back(Call::kPresent);
        return DXGI_ERROR_INVALID_CALL;
    };
    EXPECT_EQ(InvokeDxgiOverlayPresent(&queue, present), DXGI_ERROR_INVALID_CALL);
    EXPECT_EQ(queue.Calls, (std::vector{Call::kPush, Call::kPresent, Call::kPop}));

    queue.Calls.clear();
    queue.PushResult = E_FAIL;
    EXPECT_EQ(InvokeDxgiOverlayPresent(&queue, present), DXGI_ERROR_INVALID_CALL);
    EXPECT_EQ(queue.Calls, (std::vector{Call::kPush, Call::kPresent}));

    queue.Calls.clear();
    EXPECT_EQ(InvokeDxgiOverlayPresent(static_cast<FilterQueue*>(nullptr), present), DXGI_ERROR_INVALID_CALL);
    EXPECT_EQ(queue.Calls, (std::vector{Call::kPresent}));
}
#endif

TEST(SceneRecovery, DeviceRecoveryPreservesWorldSyncGate)
{
    SessionRig rig;
    auto& session = rig.Session();
    const RendererOpenDesc desc{.AssetFiles = {{"old", "Textures/old"}}};
    ASSERT_TRUE(session.Open(desc));
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto old = session.LoadTexture(*scene, "old");
    ASSERT_TRUE(old);

    rig.Backend().Controls().FailTextureMember = "Textures/old";
    testing::internal::CaptureStderr();
    ExpectError(session.Reopen(desc), RendererStage::kScene, RendererError::kInvalidAsset);
    const auto diagnostic = testing::internal::GetCapturedStderr();
    EXPECT_EQ(std::ranges::count(diagnostic, '\n'), 1);
    EXPECT_TRUE(diagnostic.contains("Renderer recovery:"));
    EXPECT_TRUE(diagnostic.contains("key=old member=Textures/old: invalid container or payload"));
    ASSERT_TRUE(session.SetSceneSyncComplete(*scene, false));
    ASSERT_TRUE(session.Release(*scene, *old));
    ASSERT_TRUE(session.Reopen(desc));
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));

    const RenderView view{.WorldToClip = {.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    ExpectError(session.PresentScene(*scene, view, kColor), RendererStage::kScene, RendererError::kSceneSyncIncomplete);
    EXPECT_EQ(Calls(rig.Backend(), BackendCall::kAcquire), 0);
    ASSERT_TRUE(session.SetSceneSyncComplete(*scene, true));
    EXPECT_EQ(session.PresentScene(*scene, view, kColor), FrameResult::kPresentRequested);
}

TEST(SceneRecovery, DeviceLostDuringResourceLoadReportsOnceAndKeepsNativeError)
{
    SessionRig rig;
    auto& session = rig.Session();
    const RendererOpenDesc desc{
        .ProjectName = "test",
        .AssetRoot = "Assets",
        .AssetFiles = {{"old", "Textures/wall.tex"}},
    };
    ASSERT_TRUE(session.Open(desc));
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    rig.Backend().FailNext(RendererStage::kScene, RendererError::kDeviceLost, kNativeFault);
    testing::internal::CaptureStderr();
    const auto failure = session.LoadTexture(*scene, "old");
    const auto diagnostic = testing::internal::GetCapturedStderr();
    ExpectError(failure, RendererStage::kScene, RendererError::kDeviceLost, kNativeFault);
    EXPECT_EQ(std::ranges::count(diagnostic, '\n'), 1);
    EXPECT_TRUE(
        diagnostic.contains("Renderer load: project=test key=old member=Assets/Textures/wall.tex: device lost"));
    EXPECT_EQ(rig.Backend().Observations().TextureReleases, 0U);
    EXPECT_EQ(session.DeviceLostError(),
              MakeRendererError(RendererStage::kScene, RendererError::kDeviceLost, kNativeFault));
}

TEST(SceneRecovery, SharedTextureReplacementSurvivesSuccessAndFailure)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    auto& store = RendererSessionTestAccess::Scenes(session);
    const RendererOpenDesc desc{.AssetFiles = {{"tile", "Textures/first.tex"}}};
    backend.Controls().TextureContents = {
        {"Textures/first.tex", "red"},
        {"Textures/next.tex", "green"},
        {"Textures/broken.tex", "blue"},
    };
    ASSERT_TRUE(session.Open(desc));
    struct SceneBinding
    {
        TextureId Texture;
        MaterialId Material;
    };
    std::array<SceneBinding, 2> bindings{};
    for (auto& binding : bindings)
    {
        const auto scene = session.CreateScene();
        ASSERT_TRUE(scene);
        const auto texture = session.LoadTexture(*scene, "tile");
        ASSERT_TRUE(texture);
        const auto material = session.CreateMaterial(*scene, *texture);
        ASSERT_TRUE(material);
        binding = {.Texture = *texture, .Material = *material};
    }
    const auto check = [&](std::string_view content)
    {
        for (const auto& [id, materialId] : bindings)
        {
            const auto* scene = store.Find(id.Scene);
            ASSERT_NE(scene, nullptr);
            const auto* material = scene->Materials.Find(materialId.Key);
            ASSERT_NE(material, nullptr);
            EXPECT_EQ(material->Texture, id);
            EXPECT_EQ(backend.TextureContent(id), content);
            ExpectError(session.Release(id.Scene, id), RendererStage::kScene, RendererError::kBusy);
        }
    };
    check("red");
    ExpectError(store.ReplaceTexture(backend, "tile", "Textures/../bad.tex"), RendererStage::kScene,
                RendererError::kInvalidReference);
    EXPECT_EQ(backend.Observations().TexturePreparations, 0U);
    ASSERT_TRUE(store.ReplaceTexture(backend, "tile", "Textures/next.tex"));
    check("green");
    ASSERT_TRUE(session.Reopen(desc));
    check("green");
    EXPECT_EQ(backend.Observations().TextureLoads, 4U);

    backend.Controls().FailReplacement = bindings.back().Texture;
    ExpectError(store.ReplaceTexture(backend, "tile", "Textures/broken.tex"), RendererStage::kScene,
                RendererError::kAssetUploadFailed);
    EXPECT_EQ(backend.Observations().TexturePreparations, 4U);
    check("green");
    ASSERT_TRUE(session.Reopen(desc));
    check("green");
    EXPECT_EQ(backend.Observations().TextureLoads, 6U);
    ASSERT_TRUE(session.Close());
    ASSERT_TRUE(session.Open(desc));
    const auto scene = session.CreateScene();
    ASSERT_TRUE(scene);
    const auto fresh = session.LoadTexture(*scene, "tile");
    ASSERT_TRUE(fresh);
    EXPECT_EQ(backend.TextureContent(*fresh), "red");
}

TEST(SceneRecovery, CloseEndsProjectAssetLifetime)
{
    SessionRig rig;
    auto& session = rig.Session();
    const RendererOpenDesc firstProject{.AssetFiles = {{"old", "Textures/old"}}};
    ASSERT_TRUE(session.Open(firstProject));
    const auto oldScene = session.CreateScene();
    ASSERT_TRUE(oldScene);
    const auto old = session.LoadTexture(*oldScene, "old");
    ASSERT_TRUE(old);

    ASSERT_TRUE(session.Reopen(firstProject));
    EXPECT_EQ(rig.Backend().Observations().TextureLoads, 2);
    ASSERT_TRUE(session.CreateMaterial(*oldScene, *old));
    ASSERT_TRUE(session.Close());

    const RendererOpenDesc secondProject{.AssetFiles = {{"new", "Textures/new"}}};
    ASSERT_TRUE(session.Open(secondProject));
    const auto next = session.CreateScene();
    ASSERT_TRUE(next);
    ExpectError(session.LoadTexture(*next, "old"), RendererStage::kScene, RendererError::kInvalidReference);
    ASSERT_TRUE(session.LoadTexture(*next, "new"));
    ASSERT_TRUE(session.Reopen(secondProject));
    EXPECT_EQ(rig.Backend().Observations().TextureLoads, 4);
    ExpectError(session.DestroyScene(*oldScene), RendererStage::kScene, RendererError::kInvalidReference);
}

TEST(Session, IndexedMeshUsesEachSubmittedTransform)
{
    constexpr IndexedQuad kQuad{.Indices = {0, 1, 2, 0, 2, 3}};
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open({.Quad = &kQuad}));
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    MeshTransform transform{.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
    const auto first = transform.Elements;
    ASSERT_EQ(session.PresentIndexedMesh(kColor, transform), FrameResult::kPresentRequested);
    const auto& observations = rig.Backend().Observations();
    if (!observations.LastTransform)
    {
        FAIL() << "No transform reached the backend";
    }
    EXPECT_EQ(observations.LastTransform->Elements, first);
    transform.Elements.at(12) = 0.5F;
    const auto second = transform.Elements;
    ASSERT_EQ(session.PresentIndexedMesh(kColor, transform), FrameResult::kPresentRequested);
    transform.Elements.fill(0);
    if (!observations.LastTransform)
    {
        FAIL() << "No transform reached the backend";
    }
    EXPECT_EQ(observations.LastTransform->Elements, second);
    ASSERT_EQ(session.PresentIndexedMesh(kColor), FrameResult::kPresentRequested);
    EXPECT_FALSE(observations.LastTransform);
    ASSERT_TRUE(session.SetPaused(true));
    EXPECT_EQ(session.PresentIndexedMesh(kColor, transform), FrameResult::kSkipped);
    EXPECT_EQ(observations.IndexedSubmissions, 3U);
}

TEST(Session, IndexedMeshSurvivesSurfaceChanges)
{
    constexpr IndexedQuad kQuad{.Indices = {0, 1, 2, 0, 2, 3}};
    SessionRig rig;
    auto& session = rig.Session();
    const auto& observations = rig.Backend().Observations();
    ASSERT_TRUE(session.Open({.Quad = &kQuad}));
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    EXPECT_EQ(session.PresentIndexedMesh(kColor), FrameResult::kPresentRequested);
    EXPECT_EQ(session.PresentIndexedMesh(kColor), FrameResult::kPresentRequested);
    ASSERT_TRUE(session.Detach(kIdA));
    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    EXPECT_EQ(session.PresentIndexedMesh(kColor), FrameResult::kPresentRequested);
    EXPECT_EQ(observations.IndexedSubmissions, 3U);
    EXPECT_EQ(observations.QuadOpens, 1U);
    ASSERT_TRUE(session.Close());
    ASSERT_TRUE(session.Open({.Quad = &kQuad}));
    EXPECT_EQ(observations.QuadOpens, 2U);
    ASSERT_TRUE(session.Close());
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    ExpectError(session.PresentIndexedMesh(kColor), RendererStage::kSubmit, RendererError::kInvalidState);
    EXPECT_EQ(Calls(rig.Backend(), BackendCall::kAcquire), 3);
    EXPECT_TRUE(session.Close());
}

TEST(Session, StaleDetach)
{
    SessionRig rig;
    auto& session = rig.Session();
    const auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    ExpectError(session.Attach(kIdB, kWindow, kSize), RendererStage::kAttach, RendererError::kBusy);
    ASSERT_TRUE(session.Detach(kIdA));
    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    session.RequestDetach(kIdA);
    ASSERT_TRUE(session.Detach(kIdA));

    ASSERT_EQ(session.Present(kColor), FrameResult::kPresentRequested);
    ASSERT_FALSE(backend.Observations().Events.empty());
    const auto& presented = backend.Observations().Events.back();
    EXPECT_EQ(presented.Call, BackendCall::kPresent);
    EXPECT_EQ(presented.Surface, kIdB);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_EQ(backend.Observations().LastColor.B, kColor.B);

    session.RequestDetach(kIdB);
    session.RequestDetach(kIdA);
    EXPECT_EQ(session.Present(kColor), FrameResult::kReattach);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 2);
    EXPECT_TRUE(session.Close());
}

TEST(Session, ZeroSizeAndPausePreserveDeviceWithoutAcquiring)
{
    SessionRig rig;
    auto& session = rig.Session();
    const auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, {.Width = kSize.Width, .Height = 0}));
    EXPECT_EQ(session.Present(kColor), FrameResult::kSkipped);
    EXPECT_EQ(Calls(backend, BackendCall::kAttach), 0);
    ASSERT_TRUE(session.Detach(kIdA));

    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    ASSERT_TRUE(session.SetPaused(true));
    EXPECT_EQ(session.Present(kColor), FrameResult::kSkipped);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 0);
    EXPECT_EQ(backend.Observations().SuccessfulSubmissions, 0U);
    ASSERT_TRUE(session.SetPaused(false));
    ASSERT_EQ(session.Present(kColor), FrameResult::kPresentRequested);
    ASSERT_FALSE(backend.Observations().Events.empty());
    const auto& sample = backend.Observations().Events.back();
    EXPECT_EQ(sample.Call, BackendCall::kPresent);
    EXPECT_EQ(sample.Surface, kIdB);
    EXPECT_EQ(sample.Device, 1U);
    EXPECT_EQ(sample.SubmittedFrame, 1U);
    EXPECT_TRUE(session.Close());
}

TEST(Session, AttachFailureRollsBackSurfaceWithoutClosingDevice)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    backend.FailNext(RendererStage::kAttach, RendererError::kNativeFailure, kNativeFault);
    ExpectError(session.Attach(kIdA, kWindow, kSize), RendererStage::kAttach, RendererError::kNativeFailure,
                kNativeFault);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);

    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    EXPECT_EQ(session.Present(kColor), FrameResult::kPresentRequested);
    EXPECT_EQ(Calls(backend, BackendCall::kOpen), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kClose), 0);
    EXPECT_TRUE(session.Close());
}

TEST(Session, TriangleUpdatesWithinGenerationAndResumesAfterReattach)
{
    constexpr auto kInitial = std::to_array<TriangleVertex>({
        {.X = -0.75F, .Y = -0.25F, .Color = {.R = 1.0F}},
        {.X = -0.25F, .Y = -0.25F, .Color = {.G = 1.0F}},
        {.X = -0.5F, .Y = 0.75F, .Color = {.B = 1.0F}},
    });
    auto updated = kInitial;
    updated.front().X = 0.25F;
    updated.front().Color = {.B = 1.0F};

    SessionRig rig;
    auto& session = rig.Session();
    const auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    ASSERT_TRUE(session.SetPaused(true));
    EXPECT_EQ(session.PresentTriangle(kColor, kInitial), FrameResult::kSkipped);
    EXPECT_EQ(Calls(backend, BackendCall::kPrepareTriangle), 0);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 0);

    ASSERT_TRUE(session.SetPaused(false));
    EXPECT_EQ(session.PresentTriangle(kColor, kInitial), FrameResult::kPresentRequested);
    const auto initialSubmission = backend.Observations().LastTriangle;
    if (!initialSubmission)
    {
        FAIL() << "No initial triangle reached the backend";
    }
    EXPECT_EQ(initialSubmission->front().X, -0.75F);
    EXPECT_EQ(session.PresentTriangle(kColor, updated), FrameResult::kPresentRequested);
    const auto updatedSubmission = backend.Observations().LastTriangle;
    if (!updatedSubmission)
    {
        FAIL() << "No updated triangle reached the backend";
    }
    EXPECT_EQ(updatedSubmission->front().X, 0.25F);
    EXPECT_EQ(updatedSubmission->front().Color.B, 1.0F);
    EXPECT_EQ(Calls(backend, BackendCall::kAttach), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 0);

    session.RequestDetach(kIdA);
    EXPECT_EQ(session.PresentTriangle(kColor, updated), FrameResult::kReattach);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 2);
    ASSERT_TRUE(session.Attach(kIdB, kWindow, kSize));
    updated.front().X = 0.5F;
    EXPECT_EQ(session.PresentTriangle(kColor, updated), FrameResult::kPresentRequested);
    const auto reattachedSubmission = backend.Observations().LastTriangle;
    if (!reattachedSubmission)
    {
        FAIL() << "No triangle reached the backend after reattaching";
    }
    EXPECT_EQ(reattachedSubmission->front().X, 0.5F);
    EXPECT_EQ(backend.Observations().Events.back().Surface, kIdB);
    EXPECT_TRUE(session.Close());
}

TEST(Session, RevocationDuringAttachReportsAnUnusableSurface)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    BackendGate attach;
    backend.Controls().AttachGate = &attach;
    ASSERT_TRUE(session.Open());
    bool entered{};
    std::jthread notifier(
        [&]
        {
            entered = attach.Entered.try_acquire_for(BackendGate::kDeadline);
            session.RequestDetach(kIdA);
            attach.Resume.release();
        });

    const auto attached = session.Attach(kIdA, kWindow, kSize);
    notifier.join();
    EXPECT_TRUE(entered);
    ExpectError(attached, RendererStage::kAttach, RendererError::kInvalidSurface);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_TRUE(session.Detach(kIdA));
    EXPECT_TRUE(session.Close());
}

void ExpectAcquireRevocation(AcquireResult acquisition)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    BackendGate acquire;
    backend.Controls().AcquireGate = &acquire;
    backend.Controls().NextAcquire = acquisition;
    bool entered{};
    bool admittedBeforeRevocation{};
    std::jthread notifier(
        [&]
        {
            entered = acquire.Entered.try_acquire_for(BackendGate::kDeadline);
            admittedBeforeRevocation = RendererSessionTestAccess::HasAdmittedSubmission(session);
            session.RequestDetach(kIdA);
            acquire.Resume.release();
        });

    const auto result = session.Present(kColor);
    notifier.join();
    EXPECT_TRUE(entered);
    EXPECT_FALSE(admittedBeforeRevocation);
    EXPECT_TRUE(backend.Observations().SawRevocationDuringAcquire);
    EXPECT_EQ(result, FrameResult::kReattach);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 0);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_TRUE(session.Close());
    EXPECT_TRUE(std::ranges::all_of(backend.Observations().Events,
                                    [owner = std::this_thread::get_id()](const BackendEvent& event)
                                    { return event.Thread == owner; }));
}

TEST(Session, RevocationWithSkippedAcquireRetiresSurface) { ExpectAcquireRevocation(AcquireResult::kSkipped); }

TEST(Session, RevocationAfterAcquireRetiresSurfaceWithoutSubmitting) { ExpectAcquireRevocation(AcquireResult::kReady); }

TEST(Session, RevocationAfterSubmitAdmissionRetiresTheInFlightFrame)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    BackendGate submit;
    backend.Controls().SubmitGate = &submit;
    bool entered{};
    bool admittedBeforeRevocation{};
    bool admittedAfterRevocation{};
    std::jthread notifier(
        [&]
        {
            entered = submit.Entered.try_acquire_for(BackendGate::kDeadline);
            admittedBeforeRevocation = RendererSessionTestAccess::HasAdmittedSubmission(session);
            session.RequestDetach(kIdA);
            admittedAfterRevocation = RendererSessionTestAccess::HasAdmittedSubmission(session);
            submit.Resume.release();
        });

    const auto result = session.Present(kColor);
    notifier.join();
    EXPECT_TRUE(entered);
    EXPECT_TRUE(admittedBeforeRevocation);
    EXPECT_TRUE(admittedAfterRevocation);
    EXPECT_TRUE(submit.Resumed);
    EXPECT_EQ(result, FrameResult::kReattach);
    EXPECT_FALSE(RendererSessionTestAccess::HasAdmittedSubmission(session));
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    EXPECT_EQ(backend.Observations().SuccessfulSubmissions, 1U);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    ASSERT_FALSE(backend.Observations().Events.empty());
    const auto& retired = backend.Observations().Events.back();
    EXPECT_EQ(retired.Call, BackendCall::kRetireSurface);
    EXPECT_EQ(retired.SubmittedFrame, 1U);
    EXPECT_TRUE(session.Close());
}

TEST(Session, AcquireFailureDoesNotSubmit)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    backend.FailNext(RendererStage::kAcquire, RendererError::kNativeFailure, kNativeFault);

    ExpectError(session.Present(kColor), RendererStage::kAcquire, RendererError::kNativeFailure, kNativeFault);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 0);
    ExpectError(session.Close(), RendererStage::kAcquire, RendererError::kNativeFailure, kNativeFault);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_TRUE(session.Close());
}

TEST(Session, TrianglePreparationFailureDoesNotAcquire)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    backend.Controls().NextTrianglePreparationError =
        MakeRendererError(RendererStage::kSubmit, RendererError::kShaderUnavailable);

    ExpectError(session.PresentTriangle(kColor, {}), RendererStage::kSubmit, RendererError::kShaderUnavailable);
    EXPECT_EQ(Calls(backend, BackendCall::kPrepareTriangle), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kAcquire), 0);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 0);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    ExpectError(session.Close(), RendererStage::kSubmit, RendererError::kShaderUnavailable);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kClose), 1);
}

TEST(Session, AcquireSkipAndReattachDoNotSubmit)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    backend.Controls().NextAcquire = AcquireResult::kSkipped;
    EXPECT_EQ(session.Present(kColor), FrameResult::kSkipped);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 0);

    backend.Controls().NextAcquire = AcquireResult::kReattach;
    EXPECT_EQ(session.Present(kColor), FrameResult::kReattach);
    EXPECT_EQ(backend.Observations().SuccessfulSubmissions, 0U);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_TRUE(session.Attach(kIdB, kWindow, kSize));
    EXPECT_TRUE(session.Close());
}

TEST(Session, SubmitFailure)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    backend.FailNext(RendererStage::kSubmit, RendererError::kNativeFailure, kNativeFault);

    ExpectError(session.Present(kColor), RendererStage::kSubmit, RendererError::kNativeFailure, kNativeFault);
    EXPECT_EQ(Calls(backend, BackendCall::kSubmit), 1);
    EXPECT_EQ(backend.Observations().SuccessfulSubmissions, 0U);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 0);
    ExpectError(session.Close(), RendererStage::kSubmit, RendererError::kNativeFailure, kNativeFault);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_TRUE(session.Close());
}

TEST(Session, RevocationDuringPresentationReportsTheReturnedCallOnce)
{
    SessionRig rig;
    auto& session = rig.Session();
    auto& backend = rig.Backend();
    BackendGate present;
    backend.Controls().PresentGate = &present;
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    bool entered{};
    std::jthread notifier(
        [&]
        {
            entered = present.Entered.try_acquire_for(BackendGate::kDeadline);
            session.RequestDetach(kIdA);
            present.Resume.release();
        });

    const auto frame = session.Present(kColor);
    notifier.join();
    EXPECT_TRUE(entered);
    EXPECT_EQ(frame, FrameResult::kPresentRequested);
    EXPECT_EQ(session.Present(kColor), FrameResult::kReattach);
    EXPECT_EQ(Calls(backend, BackendCall::kPresent), 1);
    EXPECT_EQ(Calls(backend, BackendCall::kRetireSurface), 1);
    EXPECT_TRUE(session.Close());
}

TEST(Session, WrongThreadCannotDetachOrClose)
{
    SessionRig rig;
    auto& session = rig.Session();
    ASSERT_TRUE(session.Open());
    ASSERT_TRUE(session.Attach(kIdA, kWindow, kSize));
    Status detach;
    Status close;
    std::jthread wrong(
        [&]
        {
            detach = session.Detach(kIdA);
            close = session.Close();
        });
    wrong.join();

    ExpectError(detach, RendererStage::kDrain, RendererError::kWrongThread);
    ExpectError(close, RendererStage::kDrain, RendererError::kWrongThread);
    EXPECT_EQ(Calls(rig.Backend(), BackendCall::kRetireSurface), 0);
    EXPECT_EQ(session.Present(kColor), FrameResult::kPresentRequested);
    EXPECT_TRUE(session.Close());
}
} // namespace
} // namespace pg::renderer::detail
