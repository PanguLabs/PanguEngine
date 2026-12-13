#include "FrameBackend.h"
#include "NativeSurface.h"
#include "RenderSceneStore.h"
#include "SceneDrawData.h"

#include <Check.h>
#include <Error.h>
#include <RenderScene.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>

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
} // namespace

RendererSession::RendererSession(std::unique_ptr<detail::FrameBackend> backend) noexcept
    : Backend(std::move(backend))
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
    Scenes->SetAssetFiles(std::move(desc.AssetFiles), desc.AssetRoot, desc.ProjectName);
    return Backend->Open(std::move(desc));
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
    return Scenes->DestroyScene(scene);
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
    std::string_view detail;
    if (const auto loaded = load(*id, *member, detail); !loaded)
    {
        const auto error = ObserveDeviceError(loaded.error());
        Scenes->ReportAssetFailure("load", key, error, detail);
        if (State != SessionState::kDeviceLost)
        {
            Backend->ReleaseResource(*id);
        }
        [[maybe_unused]] const auto released = Scenes->Release(scene, *id);
        return std::unexpected(error);
    }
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
    if (draw.Triangle != nullptr || draw.Indexed || draw.Scene != nullptr)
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
    if (IsDetachRequested())
    {
        return RetireForReattach();
    }
    if (const auto presented = Backend->PresentImage(); !presented)
    {
        return FailFrame(presented.error());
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

    const bool recoveryPaused = State == SessionState::kRecoveryPaused;
    if (!recoveryPaused && State != SessionState::kDeviceLostClosed)
    {
        [[maybe_unused]] const auto retired = RetireAttachment();
        [[maybe_unused]] const auto closed = CloseDevice();
    }

    const auto error = std::exchange(FirstCloseError, std::nullopt);
    Scenes->Reset();
    HasIndexedMesh = false;
    Paused = false;
    State = SessionState::kClosed;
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
    if (State == SessionState::kClosing || DeviceLostError())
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
            [[maybe_unused]] const auto error = ObserveDeviceError(retired.error());
        }
    }
    if (Attachment != AttachmentState::kNone)
    {
        Attachment = AttachmentState::kNone;
        SetActiveSurface(SurfaceId{});
    }
    const auto lost = DeviceLostError();
    return lost ? Status{std::unexpected(*lost)} : Status{};
}

Status RendererSession::CloseDevice() noexcept
{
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
} // namespace pg::renderer
