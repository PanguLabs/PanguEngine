#include "FrameBackend.h"
#include "NativeSurface.h"
#include "RenderSceneStore.h"
#include "SceneDrawData.h"
#include "SceneReplacement.h"
#include "SceneTransfers.h"

#include <Check.h>
#include <Error.h>
#include <OverlayDraw.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneResourceSource.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace pg::renderer
{
namespace
{
[[nodiscard]] std::atomic_flag& ProcessReservation() noexcept
{
    static constinit std::atomic_flag reserved;
    return reserved;
}

[[nodiscard]] std::unexpected<Error> Reject(RendererStage stage, RendererError cause) noexcept
{
    return std::unexpected(MakeRendererError(stage, cause));
}

[[nodiscard]] bool IsFinite(const TriangleVertex& vertex) noexcept
{
    const auto& color = vertex.Color;
    return std::isfinite(vertex.X) && std::isfinite(vertex.Y) && std::isfinite(color.R) && std::isfinite(color.G) &&
           std::isfinite(color.B) && std::isfinite(color.A);
}

using AtlasSizes = std::map<OverlayTextureId, PixelSize>;

[[nodiscard]] Status ValidateAtlasBatch(std::span<const OverlayAtlasUpdate> updates, std::uint64_t generation,
                                        AtlasSizes& atlas) noexcept
{
    constexpr std::uint32_t kMaxExtent = 16384;
    for (const auto& [kind, id, region, pitch, pixels] : updates)
    {
        if (id.DeviceGeneration != generation || id.Value == 0)
        {
            return Reject(RendererStage::kSubmit, RendererError::kInvalidReference);
        }
        const auto found = atlas.find(id);
        if (kind == OverlayAtlasUpdateKind::kCreate)
        {
            if (found != atlas.end())
            {
                return Reject(RendererStage::kSubmit, RendererError::kInvalidReference);
            }
            if (region.X != 0 || region.Y != 0 || region.Width > kMaxExtent || region.Height > kMaxExtent)
            {
                return Reject(RendererStage::kSubmit, RendererError::kTextureExtentUnsupported);
            }
            atlas.emplace(id, PixelSize{.Width = region.Width, .Height = region.Height});
        }
        else
        {
            if (found == atlas.end() || found->second.Width == 0)
            {
                return Reject(RendererStage::kSubmit, RendererError::kInvalidReference);
            }
            if (kind == OverlayAtlasUpdateKind::kDestroy)
            {
                // 保留本代次的已销毁 ID，不能用同一标识复活纹理。
                found->second = {};
                continue;
            }
            const auto [width, height] = found->second;
            if (kind != OverlayAtlasUpdateKind::kUpdate || region.X > width || region.Y > height ||
                region.Width > width - region.X || region.Height > height - region.Y)
            {
                return Reject(RendererStage::kSubmit, RendererError::kInvalidAsset);
            }
        }
        constexpr std::size_t kBytesPerPixel = 4;
        const std::size_t rowBytes = region.Width * kBytesPerPixel;
        if (region.Height == 0 || rowBytes == 0 || pitch < rowBytes || pixels.size() < rowBytes ||
            region.Height - 1 > (pixels.size() - rowBytes) / pitch)
        {
            return Reject(RendererStage::kSubmit, RendererError::kInvalidAsset);
        }
    }
    return {};
}

[[nodiscard]] Status ClipOverlayRanges(const OverlayDraw& overlay, PixelSize size, const AtlasSizes& atlas,
                                       std::vector<OverlayRange>& visible) noexcept
{
    constexpr auto kMaxBaseVertex = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
    if (!std::ranges::all_of(overlay.Vertices,
                             [](const OverlayVertex& vertex)
                             {
                                 return std::isfinite(vertex.X) && std::isfinite(vertex.Y) && std::isfinite(vertex.U) &&
                                        std::isfinite(vertex.V);
                             }))
    {
        return Reject(RendererStage::kSubmit, RendererError::kInvalidVertex);
    }
    visible.reserve(overlay.Ranges.size());
    for (auto range : overlay.Ranges)
    {
        auto& clip = range.Clip;
        if (range.IndexCount == 0 || clip.Width == 0 || clip.Height == 0 || clip.X >= size.Width ||
            clip.Y >= size.Height)
        {
            continue;
        }
        clip.Width = std::min(clip.Width, size.Width - clip.X);
        clip.Height = std::min(clip.Height, size.Height - clip.Y);
        const auto texture = atlas.find(range.Texture);
        if (texture == atlas.end() || texture->second.Width == 0)
        {
            return Reject(RendererStage::kSubmit, RendererError::kInvalidReference);
        }
        if (range.FirstIndex > overlay.Indices.size() || range.IndexCount > overlay.Indices.size() - range.FirstIndex ||
            range.IndexCount % 3 != 0 || range.BaseVertex > kMaxBaseVertex ||
            range.BaseVertex >= overlay.Vertices.size())
        {
            return Reject(RendererStage::kSubmit, RendererError::kInvalidVertex);
        }
        const auto indices = overlay.Indices.subspan(range.FirstIndex, range.IndexCount);
        if (!std::ranges::all_of(indices, [&](std::uint32_t index)
                                 { return index < overlay.Vertices.size() - range.BaseVertex; }))
        {
            return Reject(RendererStage::kSubmit, RendererError::kInvalidVertex);
        }
        visible.push_back(range);
    }
    return {};
}
} // namespace

RendererSession::RendererSession(std::unique_ptr<detail::FrameBackend> backend) noexcept
    : Transfers(std::make_unique<detail::SceneTransfers>())
    , Backend(std::move(backend))
    , Scenes(std::make_unique<detail::RenderSceneStore>())
{
    PG_CHECK(Backend != nullptr, "RendererSession requires a backend");
    Backend->Session = this;
}

RendererSession::~RendererSession() noexcept
{
    if (State == SessionState::kClosed)
    {
        return;
    }
    PG_CHECK(OwnerThread() == std::this_thread::get_id(), "RendererSession must be destroyed on its session thread");
    [[maybe_unused]] const auto closed = Close();
    PG_CHECK(State == SessionState::kClosed, "RendererSession destruction requires completed surface retirement");
}

Status RendererSession::Open() noexcept { return Open({}); }

Status RendererSession::Open(RendererOpenDesc desc) noexcept
{
    if (ProcessReservation().test_and_set(std::memory_order_acquire))
    {
        return Reject(RendererStage::kOpen, RendererError::kBusy);
    }
    SetOwner(std::this_thread::get_id());
    State = SessionState::kOpen;
    if (const auto opened = OpenDevice(std::move(desc)); !opened)
    {
        FirstCloseError = ObserveDeviceError(opened.error());
        return Close();
    }
    return {};
}

Status RendererSession::OpenDevice(RendererOpenDesc desc) noexcept
{
    HasIndexedMesh = desc.Quad != nullptr;
    if (desc.Quad != nullptr &&
        (!std::ranges::all_of(desc.Quad->Vertices, IsFinite) ||
         !std::ranges::all_of(desc.Quad->Indices, [&](auto index) { return index < desc.Quad->Vertices.size(); })))
    {
        return Reject(RendererStage::kOpen, RendererError::kInvalidVertex);
    }
    if (const auto files = Scenes->SetAssetFiles(std::move(desc.AssetFiles), desc.AssetRoot, desc.ProjectName); !files)
    {
        return files;
    }
    const auto opened = Backend->Open(std::move(desc));
    if (opened)
    {
        // ProcessReservation 串行化设备打开，跨会话也不复用已发出的代次。
        static std::uint64_t generation{};
        if (generation == std::numeric_limits<std::uint64_t>::max())
        {
            return Reject(RendererStage::kOpen, RendererError::kInvalidState);
        }
        OverlayGeneration = ++generation;
        return Transfers->Open(OverlayGeneration);
    }
    return opened;
}

Status RendererSession::Reopen(RendererOpenDesc desc) noexcept
{
    const auto owner = OwnerThread();
    if (owner == std::thread::id{})
    {
        return Open(std::move(desc));
    }
    if (owner != std::this_thread::get_id())
    {
        return Reject(RendererStage::kOpen, RendererError::kWrongThread);
    }
    if (const auto lost = DeviceLostError())
    {
        return std::unexpected(*lost);
    }
    if (ClosingSession)
    {
        return Reject(RendererStage::kOpen, RendererError::kInvalidState);
    }
    if (State != SessionState::kRecoveryPaused)
    {
        if (const auto retired = RetireAttachment(); !retired)
        {
            return retired;
        }
        if (const auto closed = CloseDevice(); !closed)
        {
            return closed;
        }
    }

    State = SessionState::kClosing;
    FirstCloseError.reset();
    Paused = false;
    if (const auto opened = OpenDevice(std::move(desc)); !opened)
    {
        FirstCloseError = ObserveDeviceError(opened.error());
        return std::unexpected(*FirstCloseError);
    }
    if (const auto restored = Scenes->RestoreResources(*Backend); !restored)
    {
        const auto error = ObserveDeviceError(restored.error());
        FirstCloseError = error;
        if (State != SessionState::kDeviceLost)
        {
            if (const auto retired = RetireAttachment(); !retired)
            {
                return retired;
            }
            if (const auto closed = CloseDevice(); !closed)
            {
                return closed;
            }
            State = SessionState::kRecoveryPaused;
        }
        return std::unexpected(error);
    }
    State = SessionState::kOpen;
    return {};
}

std::optional<Error> RendererSession::RecoveryError() const noexcept
{
    return State == SessionState::kRecoveryPaused ? FirstCloseError : std::nullopt;
}

std::optional<Error> RendererSession::DeviceLostError() const noexcept
{
    return State == SessionState::kDeviceLost || State == SessionState::kDeviceLostClosed ? FirstCloseError
                                                                                          : std::nullopt;
}

Error RendererSession::ObserveDeviceError(Error error) noexcept
{
    if (const auto lost = DeviceLostError())
    {
        return *lost;
    }
    if (error.Domain() == kRendererErrorDomain && GetRendererCause(error) == RendererError::kDeviceLost)
    {
        State = SessionState::kDeviceLost;
        FirstCloseError = error;
    }
    return error;
}

Result<SceneId> RendererSession::CreateScene() noexcept
{
    return CanOperate(RendererStage::kScene).transform([&] { return Scenes->CreateScene(); });
}

Result<std::unique_ptr<SceneChange>> RendererSession::PrepareSceneChange(const SceneChangeDesc& desc) noexcept
{
    if (const auto ready = CanRender(RendererStage::kScene); !ready)
    {
        return std::unexpected(ready.error());
    }
    return detail::SceneReplacement::Prepare(*this, desc)
        .transform_error([this](Error error) { return ObserveDeviceError(error); });
}

Status RendererSession::DestroyScene(SceneId scene) noexcept
{
    if (const auto ready = CanOperate(RendererStage::kScene); !ready)
    {
        return ready;
    }
    if (const auto* records = Scenes->Find(scene); records != nullptr && State == SessionState::kOpen)
    {
        records->Meshes.Visit([&](detail::RenderSlot slot, const auto&)
                              { Backend->ReleaseResource(MeshId{.Scene = scene, .Key = slot}); });
        records->Textures.Visit([&](detail::RenderSlot slot, const auto&)
                                { Backend->ReleaseResource(TextureId{.Scene = scene, .Key = slot}); });
    }
    // 无窗口会话可能永不呈现。整场景退役后统一领取，录制中及队列尚未完成的分配仍受保护。
    return Scenes->DestroyScene(scene).transform([&] { Transfers->Collect(); });
}

template <typename Id, typename Register, typename Load>
Result<Id> RendererSession::LoadSceneFile(SceneId scene, std::string_view key, std::string_view prefix,
                                          Register registerFile, Load load) noexcept
{
    if (const auto ready = CanOperate(RendererStage::kScene); !ready)
    {
        return std::unexpected(ready.error());
    }
    const auto* member = Scenes->ResolveMember(key, prefix);
    if (member == nullptr)
    {
        const auto error = MakeRendererError(RendererStage::kScene, RendererError::kInvalidReference);
        Scenes->ReportAssetFailure("load", key, error);
        return std::unexpected(error);
    }
    const auto id = std::invoke(registerFile, *Scenes, scene, key);
    if (!id)
    {
        Scenes->ReportAssetFailure("load", key, id.error(), "invalid scene or asset key");
        return id;
    }
    if (State == SessionState::kRecoveryPaused)
    {
        return id;
    }
    Scenes->SetFileState(*id, detail::ResourceState::kUploading);
    std::string_view detail;
    if (const auto loaded = load(*id, *member, detail); !loaded)
    {
        Scenes->SetFileState(*id, detail::ResourceState::kFailed);
        const auto error = ObserveDeviceError(loaded.error());
        Scenes->ReportAssetFailure("load", key, error, detail);
        if (State != SessionState::kDeviceLost)
        {
            Backend->ReleaseResource(*id);
        }
        [[maybe_unused]] const auto released = Scenes->Release(scene, *id);
        Transfers->Collect();
        return std::unexpected(error);
    }
    Scenes->SetFileState(*id, detail::ResourceState::kReady);
    return id;
}

Result<MeshId> RendererSession::LoadMesh(SceneId scene, std::string_view key) noexcept
{
    return LoadSceneFile<MeshId>(scene, key, "Meshes/", &detail::RenderSceneStore::RegisterMesh,
                                 [&](MeshId id, std::string_view member, std::string_view& failureDetail)
                                 {
                                     return Backend->LoadMeshResource(id, member, failureDetail)
                                         .and_then([&] { return Scenes->SetMeshLayout(id, Backend->MeshLayout(id)); });
                                 });
}

Result<TextureId> RendererSession::LoadTexture(SceneId scene, std::string_view key) noexcept
{
    return LoadSceneFile<TextureId>(scene, key, "Textures/", &detail::RenderSceneStore::RegisterTexture,
                                    [&](TextureId id, std::string_view member, std::string_view& failureDetail)
                                    { return Backend->LoadTextureResource(id, member, failureDetail); });
}

Result<MeshId> RendererSession::LoadMesh(SceneId scene, MeshInput input, SceneSource<MeshInput> source) noexcept
{
    return CanRender(RendererStage::kScene)
        .and_then(
            [&]
            {
                return Scenes->LoadMesh(*Backend, scene, std::move(input), std::move(source))
                    .transform_error([this](Error error) { return ObserveDeviceError(error); });
            });
}

Result<TextureId> RendererSession::LoadTexture(SceneId scene, TextureInput input,
                                               SceneSource<TextureInput> source) noexcept
{
    return CanRender(RendererStage::kScene)
        .and_then(
            [&]
            {
                return Scenes->LoadTexture(*Backend, scene, std::move(input), std::move(source))
                    .transform_error([this](Error error) { return ObserveDeviceError(error); });
            });
}

Result<MaterialId> RendererSession::CreateMaterial(SceneId scene, TextureId texture) noexcept
{
    return CanOperate(RendererStage::kScene).and_then([&] { return Scenes->CreateMaterial(scene, texture); });
}

Result<InstanceId> RendererSession::AddInstance(SceneId scene, const InstanceDesc& desc) noexcept
{
    return CanOperate(RendererStage::kScene).and_then([&] { return Scenes->AddInstance(scene, desc); });
}

Status RendererSession::UpdateInstance(SceneId scene, InstanceId instance, const InstanceDesc& desc) noexcept
{
    return CanOperate(RendererStage::kScene).and_then([&] { return Scenes->UpdateInstance(scene, instance, desc); });
}

Status RendererSession::RemoveInstance(SceneId scene, InstanceId instance) noexcept
{
    return CanOperate(RendererStage::kScene).and_then([&] { return Scenes->RemoveInstance(scene, instance); });
}

Status RendererSession::SetSceneSyncComplete(SceneId scene, bool complete) noexcept
{
    if (const auto ready = CanOperate(RendererStage::kScene); !ready)
    {
        return ready;
    }
    return Scenes->SetSyncComplete(scene, complete) ? Status{}
                                                    : Reject(RendererStage::kScene, RendererError::kInvalidReference);
}

Status RendererSession::RetireSceneInstances(SceneId scene, std::span<const InstanceId> instances) noexcept
{
    {
        const std::scoped_lock lock(PublicationMutex);
        if (LastOwner != std::this_thread::get_id())
        {
            return Reject(RendererStage::kScene, RendererError::kWrongThread);
        }
        if (Owner == std::thread::id{})
        {
            return {};
        }
    }
    for (const auto instance : instances)
    {
        if (Scenes->FindInstance(scene, instance) != nullptr)
        {
            [[maybe_unused]] const auto removed = Scenes->RemoveInstance(scene, instance);
        }
    }
    [[maybe_unused]] const bool reset = Scenes->SetSyncComplete(scene, true);
    return {};
}

template <typename Id>
Status RendererSession::RetireResource(SceneId scene, Id id) noexcept
{
    {
        const std::scoped_lock lock(PublicationMutex);
        if (LastOwner != std::this_thread::get_id())
        {
            return Reject(RendererStage::kScene, RendererError::kWrongThread);
        }
        if (Owner == std::thread::id{})
        {
            return {};
        }
    }
    if (id.Scene != scene)
    {
        return Reject(RendererStage::kScene, RendererError::kInvalidReference);
    }
    const auto released = Scenes->Release(scene, id);
    if (!released)
    {
        return GetRendererCause(released.error()) == RendererError::kInvalidReference ? Status{} : released;
    }
    if constexpr (!std::is_same_v<Id, MaterialId>)
    {
        if (State == SessionState::kOpen)
        {
            Backend->ReleaseResource(id);
            Transfers->Collect();
        }
    }
    return {};
}

Status RendererSession::RetireSceneResource(SceneId scene, MeshId mesh) noexcept { return RetireResource(scene, mesh); }

Status RendererSession::RetireSceneResource(SceneId scene, TextureId texture) noexcept
{
    return RetireResource(scene, texture);
}

Status RendererSession::RetireSceneResource(SceneId scene, MaterialId material) noexcept
{
    return RetireResource(scene, material);
}

Status RendererSession::Release(SceneId scene, MeshId mesh) noexcept
{
    return CanOperate(RendererStage::kScene)
        .and_then([&] { return Scenes->Release(scene, mesh); })
        .transform(
            [&]
            {
                if (State == SessionState::kOpen)
                {
                    Backend->ReleaseResource(mesh);
                    Transfers->Collect();
                }
            });
}

Status RendererSession::Release(SceneId scene, TextureId texture) noexcept
{
    return CanOperate(RendererStage::kScene)
        .and_then([&] { return Scenes->Release(scene, texture); })
        .transform(
            [&]
            {
                if (State == SessionState::kOpen)
                {
                    Backend->ReleaseResource(texture);
                    Transfers->Collect();
                }
            });
}

Status RendererSession::Release(SceneId scene, MaterialId material) noexcept
{
    return CanOperate(RendererStage::kScene).and_then([&] { return Scenes->Release(scene, material); });
}

Status RendererSession::Attach(SurfaceId id, NativeSurface surface, PixelSize size) noexcept
{
    if (const auto ready = CanRender(RendererStage::kAttach); !ready)
    {
        return ready;
    }
    if (!id.IsValid())
    {
        return Reject(RendererStage::kAttach, RendererError::kInvalidSurface);
    }
    if (Attachment != AttachmentState::kNone)
    {
        return Reject(RendererStage::kAttach, RendererError::kBusy);
    }

    SetActiveSurface(id);
    if (size.Width == 0 || size.Height == 0)
    {
        Attachment = AttachmentState::kZeroSize;
        return {};
    }

    Attachment = AttachmentState::kAttached;
    AttachmentSize = size;
    const auto attached = Backend->Attach(surface, size);
    if (!attached)
    {
        [[maybe_unused]] const auto error = ObserveDeviceError(attached.error());
    }
    if (!attached || IsDetachRequested())
    {
        if (const auto retired = RetireAttachment(); !retired)
        {
            return retired;
        }
        return attached ? Reject(RendererStage::kAttach, RendererError::kInvalidSurface) : attached;
    }
    return {};
}

Status RendererSession::Detach(SurfaceId id) noexcept
{
    const auto owner = OwnerThread();
    if (owner == std::thread::id{})
    {
        return {};
    }
    if (owner != std::this_thread::get_id())
    {
        return Reject(RendererStage::kDrain, RendererError::kWrongThread);
    }
    return id == ActiveSurface ? RetireAttachment() : Status{};
}

void RendererSession::RequestDetach(SurfaceId id) noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    if (!id.IsValid() || id != ActiveSurface)
    {
        return;
    }
    if (Submission == SubmissionState::kIdle)
    {
        Submission = SubmissionState::kRevoked;
    }
    else if (Submission == SubmissionState::kAdmitted)
    {
        Submission = SubmissionState::kAdmittedThenRevoked;
    }
}

Status RendererSession::SetPaused(bool paused) noexcept
{
    if (const auto ready = CanRender(RendererStage::kAcquire); !ready)
    {
        return ready;
    }
    Paused = paused;
    return IsDetachRequested() ? RetireAttachment() : Status{};
}

Result<FrameResult> RendererSession::PresentScene(SceneId scene, const RenderView& view,
                                                  LinearColor clearColor) noexcept
{
    if (const auto ready = CanRender(RendererStage::kScene); !ready)
    {
        return std::unexpected(ready.error());
    }
    const auto draw = detail::BuildSceneDrawData(*Scenes, scene, view);
    if (!draw)
    {
        return std::unexpected(draw.error());
    }
    return PresentFrame(clearColor, {.Scene = &*draw});
}

std::uint64_t RendererSession::OverlayDeviceGeneration() const noexcept
{
    return CanRender(RendererStage::kSubmit) ? OverlayGeneration : 0;
}

Result<FrameResult> RendererSession::PresentOverlay(std::optional<SceneId> scene, const RenderView& view,
                                                    LinearColor clearColor, const OverlayDraw& overlay,
                                                    std::optional<SceneId> right) noexcept
{
    if (const auto ready = CanRender(RendererStage::kAcquire); !ready)
    {
        return std::unexpected(ready.error());
    }
    std::optional<detail::SceneDrawData> sceneDraw;
    if (scene)
    {
        auto built = detail::BuildSceneDrawData(*Scenes, *scene, view, right);
        if (built)
        {
            sceneDraw = std::move(*built);
        }
        else if (GetRendererCause(built.error()) != RendererError::kSceneSyncIncomplete)
        {
            return std::unexpected(built.error());
        }
    }
    return PresentFrame(clearColor, {.Scene = sceneDraw ? &*sceneDraw : nullptr, .Overlay = &overlay});
}

Result<FrameResult> RendererSession::Present(LinearColor color) noexcept { return PresentFrame(color, {}); }

Result<FrameResult> RendererSession::PresentIndexedMesh(LinearColor clearColor) noexcept
{
    return PresentFrame(clearColor, {.Indexed = true});
}

Result<FrameResult> RendererSession::PresentIndexedMesh(LinearColor clearColor, const MeshTransform& transform) noexcept
{
    return PresentFrame(clearColor, {.Indexed = true, .Transform = &transform});
}

Result<FrameResult> RendererSession::PresentTriangle(LinearColor clearColor,
                                                     const std::array<TriangleVertex, 3>& vertices) noexcept
{
    return PresentFrame(clearColor, {.Triangle = &vertices});
}

Result<FrameResult> RendererSession::PresentFrame(LinearColor color, detail::FrameDraw draw) noexcept
{
    if (const auto ready = CanRender(RendererStage::kAcquire); !ready)
    {
        return std::unexpected(ready.error());
    }
    Transfers->Collect();
    if (IsDetachRequested())
    {
        return RetireForReattach();
    }
    if (Paused || Attachment != AttachmentState::kAttached)
    {
        return FrameResult::kSkipped;
    }
    if (draw.Indexed && !HasIndexedMesh)
    {
        return Reject(RendererStage::kSubmit, RendererError::kInvalidState);
    }
    std::optional<AtlasSizes> nextAtlas;
    std::vector<OverlayRange> visible;
    OverlayDraw clipped;
    if (draw.Overlay != nullptr)
    {
        clipped = *draw.Overlay;
        if (!clipped.AtlasUpdates.empty())
        {
            nextAtlas = OverlayAtlasSizes;
            if (const auto valid = ValidateAtlasBatch(clipped.AtlasUpdates, OverlayGeneration, *nextAtlas); !valid)
            {
                return std::unexpected(valid.error());
            }
        }
        if (const auto valid =
                ClipOverlayRanges(clipped, AttachmentSize, nextAtlas ? *nextAtlas : OverlayAtlasSizes, visible);
            !valid)
        {
            return std::unexpected(valid.error());
        }
        clipped.Ranges = visible;
        draw.Overlay = !clipped.Ranges.empty() || !clipped.AtlasUpdates.empty() ? &clipped : nullptr;
    }
    detail::FrameCommands commands(*Transfers);
    draw.Commands = &commands;
    if (draw.Triangle != nullptr || draw.Indexed || draw.Scene != nullptr || draw.Overlay != nullptr)
    {
        if (draw.Triangle != nullptr && !std::ranges::all_of(*draw.Triangle, IsFinite))
        {
            return Reject(RendererStage::kSubmit, RendererError::kInvalidVertex);
        }
        if (const auto prepared = Backend->PrepareDraw(draw); !prepared)
        {
            return FailFrame(prepared.error());
        }
    }

    const auto acquired = Backend->Acquire();
    if (!acquired)
    {
        return FailFrame(acquired.error());
    }
    if (*acquired == detail::AcquireResult::kSkipped)
    {
        return IsDetachRequested() ? RetireForReattach() : FrameResult::kSkipped;
    }
    if (*acquired == detail::AcquireResult::kReattach || !TryAdmitSubmission())
    {
        return RetireForReattach();
    }

    const auto submitted = Backend->Submit(color, draw);
    FinishSubmission();
    if (!submitted)
    {
        return FailFrame(submitted.error());
    }
    PG_CHECK(!commands.HasUnsubmittedWork(), "Submitted scene allocations require queue evidence");
    if (IsDetachRequested())
    {
        return RetireForReattach();
    }
    const auto presented = Backend->PresentImage();
    if (!presented)
    {
        return FailFrame(presented.error());
    }
    if (*presented == detail::PresentResult::kReattach)
    {
        return RetireForReattach();
    }
    if (*presented == detail::PresentResult::kOverlayReadyToPublish)
    {
        {
            const std::scoped_lock lock(PublicationMutex);
            if (Submission == SubmissionState::kIdle)
            {
                Backend->PublishOverlay();
                if (nextAtlas)
                {
                    OverlayAtlasSizes.swap(*nextAtlas);
                }
                return FrameResult::kPresentRequested;
            }
        }
        return RetireForReattach();
    }
    if (nextAtlas)
    {
        OverlayAtlasSizes = std::move(*nextAtlas);
    }
    // 已返回的呈现调用计一次。新的撤销请求由下一次会话操作处理。
    return FrameResult::kPresentRequested;
}

Status RendererSession::Close() noexcept
{
    const auto owner = OwnerThread();
    if (owner == std::thread::id{})
    {
        return {};
    }
    if (owner != std::this_thread::get_id())
    {
        return Reject(RendererStage::kDrain, RendererError::kWrongThread);
    }

    ClosingSession = true;
    const bool recoveryPaused = State == SessionState::kRecoveryPaused;
    if (!recoveryPaused && State != SessionState::kDeviceLostClosed)
    {
        if (const auto retired = RetireAttachment(); !retired && Attachment != AttachmentState::kNone)
        {
            State = SessionState::kClosing;
            Transfers->Collect();
            return retired;
        }
        if (const auto closed = CloseDevice(); !closed && State != SessionState::kDeviceLostClosed)
        {
            return closed;
        }
    }
    else if (const auto drained = Transfers->Drain(); !drained)
    {
        return drained;
    }

    const auto error = std::exchange(FirstCloseError, std::nullopt);
    Scenes->Reset();
    HasIndexedMesh = false;
    Paused = false;
    State = SessionState::kClosed;
    ClosingSession = false;
    SetOwner({});
    ProcessReservation().clear(std::memory_order_release);
    return error && !recoveryPaused ? Status{std::unexpected(*error)} : Status{};
}

std::thread::id RendererSession::OwnerThread() const noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    return Owner;
}

void RendererSession::SetOwner(std::thread::id owner) noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    Owner = owner;
    if (owner != std::thread::id{})
    {
        LastOwner = owner;
    }
}

bool RendererSession::IsDetachRequested() const noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    return Submission == SubmissionState::kRevoked || Submission == SubmissionState::kAdmittedThenRevoked;
}

bool RendererSession::TryAdmitSubmission() noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    if (Submission != SubmissionState::kIdle)
    {
        return false;
    }
    Submission = SubmissionState::kAdmitted;
    return true;
}

void RendererSession::FinishSubmission() noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    Submission =
        Submission == SubmissionState::kAdmittedThenRevoked ? SubmissionState::kRevoked : SubmissionState::kIdle;
}

Status RendererSession::CanRender(RendererStage stage) const noexcept
{
    const auto ready = CanOperate(stage);
    const auto recovery = ready ? RecoveryError() : std::nullopt;
    return recovery ? Status{std::unexpected(*recovery)} : ready;
}

Status RendererSession::CanOperate(RendererStage stage) const noexcept
{
    const auto owner = OwnerThread();
    if (owner == std::thread::id{})
    {
        return Reject(stage, RendererError::kInvalidState);
    }
    if (owner != std::this_thread::get_id())
    {
        return Reject(stage, RendererError::kWrongThread);
    }
    if (ClosingSession || State == SessionState::kClosing || DeviceLostError())
    {
        return FirstCloseError ? std::unexpected(*FirstCloseError) : Reject(stage, RendererError::kInvalidState);
    }
    return {};
}

Status RendererSession::RetireAttachment() noexcept
{
    if (!DeviceLostError() && State != SessionState::kRecoveryPaused)
    {
        if (const auto health = Backend->CheckDevice(RendererStage::kDrain); !health)
        {
            [[maybe_unused]] const auto error = ObserveDeviceError(health.error());
        }
    }
    if (Attachment == AttachmentState::kAttached)
    {
        if (const auto retired = Backend->RetireSurface(); !retired)
        {
            const auto error = ObserveDeviceError(retired.error());
            if (!DeviceLostError())
            {
                // 保持窗口借用，下一次 Present 只重试退役。
                RequestDetach(ActiveSurface);
                return std::unexpected(
                    MakeRendererError(RendererStage::kDrain, RendererError::kSurfaceRetirementPending, error.Native()));
            }
        }
    }
    if (Attachment != AttachmentState::kNone)
    {
        Attachment = AttachmentState::kNone;
        AttachmentSize = {};
        SetActiveSurface(SurfaceId{});
    }
    const auto lost = DeviceLostError();
    return lost ? Status{std::unexpected(*lost)} : Status{};
}

Status RendererSession::CloseDevice() noexcept
{
    Backend->CancelTransfers();
    if (const auto drained = Transfers->DrainDevice(DeviceLostError().has_value(), ClosingSession); !drained)
    {
        if (!DeviceLostError())
        {
            State = SessionState::kClosing;
        }
        return drained;
    }
    OverlayAtlasSizes.clear();
    OverlayGeneration = 0;
    if (const auto closed = Backend->Close(); !closed)
    {
        const auto error = ObserveDeviceError(closed.error());
        State = SessionState::kDeviceLostClosed;
        return std::unexpected(error);
    }
    return {};
}

Result<FrameResult> RendererSession::RetireForReattach() noexcept
{
    return RetireAttachment().transform([] { return FrameResult::kReattach; });
}

Result<FrameResult> RendererSession::FailFrame(Error error) noexcept
{
    State = SessionState::kClosing;
    FirstCloseError = ObserveDeviceError(error);
    return std::unexpected(error);
}

void RendererSession::SetActiveSurface(SurfaceId id) noexcept
{
    const std::scoped_lock lock(PublicationMutex);
    ActiveSurface = id;
    Submission = SubmissionState::kIdle;
}

bool detail::FrameBackend::IsDetachRequested() const noexcept { return Session->IsDetachRequested(); }

SurfaceId detail::FrameBackend::CurrentSurfaceId() const noexcept { return Session->ActiveSurface; }

detail::SceneTransfers& detail::FrameBackend::Transfers() noexcept { return *Session->Transfers; }
} // namespace pg::renderer
