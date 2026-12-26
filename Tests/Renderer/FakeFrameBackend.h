#pragma once

#include "FrameBackend.h"

#include <OverlayDraw.h>
#include <PanguPlatform.h>
#include <RenderScene.h>
#include <RendererSession.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
enum class BackendCall : std::uint8_t
{
    kOpen,
    kAttach,
    kWaitCommandFence,
    kPrepareTriangle,
    kAcquire,
    kSubmit,
    kDrawScene,
    kDrawOverlay,
    kPresent,
    kRetireSurface,
    kClose,
};

struct BackendEvent
{
    BackendCall Call;
    SurfaceId Surface;
    std::uint64_t Device;
    std::uint64_t SubmittedFrame;
    std::thread::id Thread;
};

struct BackendGate
{
    static constexpr auto kDeadline = std::chrono::seconds(3);
    std::binary_semaphore Entered{0};
    std::binary_semaphore Resume{0};
    bool Resumed{};

    void Pause() noexcept
    {
        Entered.release();
        Resumed = Resume.try_acquire_for(kDeadline);
    }
};

struct BackendControls
{
    SceneMeshLayout MeshLayout;
    std::string_view FailTextureMember;
    std::optional<TextureId> FailReplacement;
    std::map<std::string, std::string> TextureContents;
    BackendGate* OpenGate{};
    BackendGate* AttachGate{};
    BackendGate* CloseGate{};
    BackendGate* AcquireGate{};
    BackendGate* SubmitGate{};
    BackendGate* PresentGate{};
    AcquireResult NextAcquire = AcquireResult::kReady;
    PresentResult NextPresent = PresentResult::kRequested;
    std::optional<Error> NextTrianglePreparationError;
    std::optional<Error> NextPresentError;
    std::optional<Error> NextRetireError;
    std::optional<NativeErrorCode> LostDuringCommandWait;
    std::optional<NativeErrorCode> LostBeforeDrain;
    std::optional<NativeErrorCode> LostDuringRetire;
    std::optional<NativeErrorCode> LostDuringClose;
};

struct BackendObservations
{
    std::size_t MeshLoads{};
    std::size_t MeshReleases{};
    std::size_t TextureLoads{};
    std::size_t TextureReleases{};
    std::size_t TexturePreparations{};
    std::size_t DeviceOpens{};
#if PG_PLATFORM_LINUX
    const NativeSurface* LastOpenSurface{};
#endif
    std::size_t SubmitHealthChecks{};
    std::size_t OverlayPublications{};
    std::uint64_t IndexedSubmissions{};
    std::uint64_t QuadOpens{};
    std::uint64_t SuccessfulSubmissions{};
    LinearColor LastColor;
    std::optional<MeshTransform> LastTransform;
    std::optional<RenderView> LastSceneView;
    std::optional<std::array<TriangleVertex, 3>> LastTriangle;
    std::vector<OverlayRange> LastOverlayRanges;
    bool SawRevocationDuringAcquire{};
    std::vector<BackendEvent> Events;
};

class FakeFrameBackend : public FrameBackend
{
public:
    [[nodiscard]] BackendControls& Controls() noexcept { return Script; }
    [[nodiscard]] const BackendObservations& Observations() const noexcept { return History; }

    void FailNext(RendererStage stage, RendererError cause, NativeErrorCode native) noexcept
    {
        Failures.at(static_cast<std::size_t>(stage)) = MakeRendererError(stage, cause, native);
    }

    [[nodiscard]] Status Open(RendererOpenDesc desc) noexcept override
    {
        if (desc.Quad != nullptr)
        {
            ++History.QuadOpens;
        }
        ++DeviceSerial;
        ++History.DeviceOpens;
#if PG_PLATFORM_LINUX
        History.LastOpenSurface = desc.PresentationSurface;
#endif
        Record(BackendCall::kOpen);
        if (Script.OpenGate != nullptr)
        {
            Script.OpenGate->Pause();
        }
        return TakeFailure(RendererStage::kOpen);
    }

    [[nodiscard]] Status LoadMeshResource(MeshId id, std::string_view member,
                                          std::string_view& /*failureDetail*/) noexcept override
    {
        ++History.MeshLoads;
        Meshes.emplace(id, member);
        return TakeFailure(RendererStage::kScene);
    }
    [[nodiscard]] Status LoadTextureResource(TextureId id, std::string_view member,
                                             std::string_view& /*failureDetail*/) noexcept override
    {
        ++History.TextureLoads;
        Textures.emplace(id, TextureContent(member));
        if (member == Script.FailTextureMember)
        {
            return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kInvalidAsset));
        }
        return TakeFailure(RendererStage::kScene);
    }
    [[nodiscard]] const std::string& TextureContent(TextureId id) const { return Textures.at(id); }

    [[nodiscard]] Result<TextureCommit> PrepareTextureReplacement(TextureId id,
                                                                  std::string_view member) noexcept override
    {
        ++History.TexturePreparations;
        if (id == Script.FailReplacement || !Textures.contains(id))
        {
            return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kAssetUploadFailed));
        }
        class Replacement final : public PreparedTexture
        {
        public:
            Replacement(std::string& target, std::string content)
                : Target(&target)
                , Content(std::move(content))
            {
            }
            void Commit() noexcept override { Target->swap(Content); }

        private:
            std::string* Target;
            std::string Content;
        };
        return std::make_unique<Replacement>(Textures.at(id), TextureContent(member));
    }

    [[nodiscard]] const SceneMeshLayout& MeshLayout(MeshId /*id*/) const noexcept override { return Script.MeshLayout; }
    void ReleaseResource(MeshId id) noexcept override { History.MeshReleases += Meshes.erase(id); }
    void ReleaseResource(TextureId id) noexcept override { History.TextureReleases += Textures.erase(id); }

    [[nodiscard]] Status Attach(NativeSurface /*surface*/, PixelSize /*size*/) noexcept override
    {
        Record(BackendCall::kAttach);
        if (Script.AttachGate != nullptr)
        {
            Script.AttachGate->Pause();
        }
        return TakeFailure(RendererStage::kAttach);
    }

    [[nodiscard]] Result<AcquireResult> Acquire() noexcept override
    {
        Record(BackendCall::kAcquire);
        if (const auto status = TakeFailure(RendererStage::kAcquire); !status)
        {
            return std::unexpected(status.error());
        }
        if (Script.AcquireGate != nullptr)
        {
            Script.AcquireGate->Pause();
        }
        History.SawRevocationDuringAcquire = IsDetachRequested();
        return Script.NextAcquire;
    }

    [[nodiscard]] Status Submit(LinearColor color, FrameDraw draw) noexcept override
    {
        if (Script.SubmitGate != nullptr)
        {
            Script.SubmitGate->Pause();
        }
        Record(BackendCall::kSubmit);
        History.LastColor = color;
        History.LastTransform = draw.Transform != nullptr ? std::optional{*draw.Transform} : std::nullopt;
        History.LastSceneView = draw.Scene != nullptr ? std::optional{draw.Scene->View} : std::nullopt;
        History.LastTriangle = draw.Triangle != nullptr ? std::optional{*draw.Triangle} : std::nullopt;
        if (draw.Indexed)
        {
            ++History.IndexedSubmissions;
        }
        if (const auto status = TakeFailure(RendererStage::kSubmit); !status)
        {
            return status;
        }
        if (draw.Scene != nullptr && !draw.Scene->Records.empty())
        {
            Record(BackendCall::kDrawScene);
        }
        History.LastOverlayRanges.clear();
        if (draw.Overlay != nullptr)
        {
            History.LastOverlayRanges.assign(draw.Overlay->Ranges.begin(), draw.Overlay->Ranges.end());
            if (!draw.Overlay->Ranges.empty())
            {
                Record(BackendCall::kDrawOverlay);
            }
        }
        ++History.SuccessfulSubmissions;
        return {};
    }

    [[nodiscard]] Result<PresentResult> PresentImage() noexcept override
    {
        Record(BackendCall::kPresent);
        if (Script.PresentGate != nullptr)
        {
            Script.PresentGate->Pause();
        }
        const auto error = std::exchange(Script.NextPresentError, std::nullopt);
        const auto result = std::exchange(Script.NextPresent, PresentResult::kRequested);
        return error ? Result<PresentResult>{std::unexpected(*error)} : result;
    }

    [[nodiscard]] Status CheckDevice(RendererStage stage) noexcept override
    {
        if (stage == RendererStage::kSubmit)
        {
            ++History.SubmitHealthChecks;
        }
        if (const auto lost = std::exchange(Script.LostBeforeDrain, std::nullopt))
        {
            return std::unexpected(MakeRendererError(stage, RendererError::kDeviceLost, *lost));
        }
        return {};
    }

    [[nodiscard]] Status RetireSurface() noexcept override
    {
        Record(BackendCall::kRetireSurface);
        if (const auto error = std::exchange(Script.NextRetireError, std::nullopt))
        {
            return std::unexpected(*error);
        }
        if (const auto lost = std::exchange(Script.LostDuringRetire, std::nullopt))
        {
            Script.LostBeforeDrain = lost;
        }
        return CheckDevice(RendererStage::kDrain);
    }

    [[nodiscard]] Status Close() noexcept override
    {
        History.MeshReleases += Meshes.size();
        History.TextureReleases += Textures.size();
        Meshes.clear();
        Textures.clear();
        Record(BackendCall::kClose);
        if (Script.CloseGate != nullptr)
        {
            Script.CloseGate->Pause();
        }
        Script.LostBeforeDrain = std::exchange(Script.LostDuringClose, std::nullopt);
        return CheckDevice(RendererStage::kDrain);
    }

private:
    void PublishOverlay() noexcept override { ++History.OverlayPublications; }

    [[nodiscard]] Status PrepareGeometry(FrameDraw /*draw*/) noexcept override
    {
        Record(BackendCall::kPrepareTriangle);
        const auto error = std::exchange(Script.NextTrianglePreparationError, std::nullopt);
        return error ? Status{std::unexpected(*error)} : Status{};
    }

    [[nodiscard]] Status WaitForCommandFence(RendererStage /*stage*/) noexcept override
    {
        Record(BackendCall::kWaitCommandFence);
        Script.LostBeforeDrain = std::exchange(Script.LostDuringCommandWait, std::nullopt);
        return {};
    }

    [[nodiscard]] Status TakeFailure(RendererStage stage) noexcept
    {
        const auto error = std::exchange(Failures.at(static_cast<std::size_t>(stage)), std::nullopt);
        return error ? Status{std::unexpected(*error)} : Status{};
    }

    void Record(BackendCall call) noexcept
    {
        History.Events.push_back({
            .Call = call,
            .Surface = CurrentSurfaceId(),
            .Device = DeviceSerial,
            .SubmittedFrame = History.SuccessfulSubmissions,
            .Thread = std::this_thread::get_id(),
        });
    }

    [[nodiscard]] std::string TextureContent(std::string_view member) const
    {
        const auto found = Script.TextureContents.find(std::string(member));
        return found == Script.TextureContents.end() ? std::string(member) : found->second;
    }

    std::map<MeshId, std::string> Meshes;
    std::map<TextureId, std::string> Textures;
    BackendControls Script;
    BackendObservations History;
    std::array<std::optional<Error>, static_cast<std::size_t>(RendererStage::kScene) + 1> Failures;
    std::uint64_t DeviceSerial{};
};

class RendererSessionTestAccess final
{
public:
    [[nodiscard]] static RenderSceneStore& Scenes(RendererSession& session) noexcept { return *session.Scenes; }
    [[nodiscard]] static bool IsPaused(const RendererSession& session) noexcept { return session.Paused; }

    [[nodiscard]] static const BackendObservations& ObserveFakeBackend(const RendererSession& session) noexcept
    {
        // 调用者用 FakeFrameBackend 构造了此会话。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        return static_cast<const FakeFrameBackend&>(*session.Backend).Observations();
    }

    [[nodiscard]] static FakeFrameBackend& FakeBackend(RendererSession& session) noexcept
    {
        // 调用者用 FakeFrameBackend 构造了此会话。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        return static_cast<FakeFrameBackend&>(*session.Backend);
    }

    [[nodiscard]] static RendererSession Make(std::unique_ptr<FrameBackend> backend) noexcept
    {
        return RendererSession{std::move(backend)};
    }

    [[nodiscard]] static RendererSession Make(FakeFrameBackend*& observer)
    {
        auto backend = std::make_unique<FakeFrameBackend>();
        observer = backend.get();
        return Make(std::move(backend));
    }

    [[nodiscard]] static bool HasAdmittedSubmission(const RendererSession& session) noexcept
    {
        const std::scoped_lock lock(session.PublicationMutex);
        return session.Submission == RendererSession::SubmissionState::kAdmitted ||
               session.Submission == RendererSession::SubmissionState::kAdmittedThenRevoked;
    }
};
} // namespace pg::renderer::detail
