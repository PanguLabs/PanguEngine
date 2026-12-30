#pragma once

#include "Backends/ForgeSceneResources.h"
#include "FrameBackend.h"
#include "SceneTransfers.h"

#include <OverlayDraw.h>
#include <PanguPlatform.h>
#include <RenderScene.h>
#include <RendererSession.h>

#include <SceneResourceSource.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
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
    InputPin UploadInput;
    InputPin MeshAllocation;
    InputPin TextureAllocation;
    std::vector<QueueUse> Submissions;
    std::function<void()> AfterRecord;
    bool RejectUpload{};
    std::optional<Error> AfterSubmitError;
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
    std::vector<UploadKey> Uploads;
    std::vector<MeshId> MemoryMeshUploads;
    std::vector<TextureId> MemoryTextureUploads;
    std::vector<TextureId> MemoryTexturePreparations;
    std::vector<std::weak_ptr<const void>> MemoryTextureStorage;
    std::uint32_t TextureHeight{};
    std::uint32_t TextureWidth{};
    std::size_t Cancellations{};
    std::size_t MeshLoads{};
    std::size_t MeshReleases{};
    std::size_t TextureLoads{};
    std::size_t TextureReleases{};
    std::size_t TexturePreparations{};
    std::size_t DeviceOpens{};
    std::vector<ConstantPixel> ConstantPixels;
    std::uint32_t ZeroBuffer{1};
    std::size_t DefaultSets{};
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
    [[nodiscard]] SceneTransfers& Work() noexcept { return Transfers(); }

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
        if (auto opened = TakeFailure(RendererStage::kOpen); !opened)
        {
            return opened;
        }
        auto defaults = Constants::Create([](ConstantPixel pixel) -> Result<ConstantPixel> { return pixel; },
                                          [](std::uint32_t value) -> Result<std::uint32_t> { return value; },
                                          [] -> Result<bool> { return true; });
        if (!defaults)
        {
            return std::unexpected(defaults.error());
        }
        Defaults.emplace(*defaults);
        History.ConstantPixels.push_back(Defaults->Black);
        History.ConstantPixels.push_back(Defaults->White);
        History.ZeroBuffer = Defaults->Zero;
        ++History.DefaultSets;
        return {};
    }

    [[nodiscard]] Status LoadMeshResource(MeshId id, std::string_view member,
                                          std::string_view& /*failureDetail*/) noexcept override
    {
        if (Script.MeshAllocation)
        {
            const auto tracked = Transfers().Track(std::move(Script.MeshAllocation));
            if (!tracked)
            {
                return std::unexpected(tracked.error());
            }
            TrackedMeshes.emplace(id, TrackedMesh{.Key = *tracked, .Layout = &Script.MeshLayout});
        }
        ++History.MeshLoads;
        Meshes.emplace(id, member);
        return TakeFailure(RendererStage::kScene);
    }
    [[nodiscard]] Status LoadTextureResource(TextureId id, std::string_view member,
                                             std::string_view& /*failureDetail*/) noexcept override
    {
        if (Script.UploadInput)
        {
            const auto sent =
                Transfers().Enqueue(std::move(Script.UploadInput),
                                    [&](UploadKey key) -> Status
                                    {
                                        if (Script.RejectUpload)
                                        {
                                            return std::unexpected(MakeRendererError(
                                                RendererStage::kScene, RendererError::kAssetUploadFailed));
                                        }
                                        History.Uploads.push_back(key);
                                        return {};
                                    });
            if (!sent)
            {
                return sent;
            }
        }
        if (Script.TextureAllocation)
        {
            const auto tracked = Transfers().Track(std::move(Script.TextureAllocation));
            if (!tracked)
            {
                return std::unexpected(tracked.error());
            }
            Allocations.emplace(id, *tracked);
        }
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

    [[nodiscard]] const SceneMeshLayout& MeshLayout(MeshId id) const noexcept override
    {
        const auto it = TrackedMeshes.find(id);
        return it == TrackedMeshes.end() ? Script.MeshLayout : *it->second.Layout;
    }
    void ReleaseResource(MeshId id) noexcept override
    {
        if (const auto node = TrackedMeshes.extract(id); !node.empty())
        {
            Transfers().Retire(node.mapped().Key);
        }
        History.MeshReleases += Meshes.erase(id);
    }
    void ReleaseResource(TextureId id) noexcept override
    {
        if (const auto node = Allocations.extract(id); !node.empty())
        {
            Transfers().Retire(node.mapped());
        }
        History.TextureReleases += Textures.erase(id);
    }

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
            for (const auto use : Script.Submissions)
            {
                draw.Commands->Submitted(use);
            }
            if (Script.AfterSubmitError)
            {
                return std::unexpected(*Script.AfterSubmitError);
            }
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
        if (Defaults)
        {
            Defaults.reset();
            --History.DefaultSets;
        }
        TrackedMeshes.clear();
        Allocations.clear();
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
    using Constants = DeviceConstants<ConstantPixel, std::uint32_t, bool>;
    std::optional<Constants> Defaults;
    [[nodiscard]] Result<ResourceCommit> UploadMesh(MeshId id, const MeshInput& /*input*/,
                                                    SceneMeshLayout layout) noexcept override
    {
        if (const auto ok = TakeFailure(RendererStage::kScene); !ok)
        {
            return std::unexpected(ok.error());
        }
        const auto data = std::make_shared<SceneMeshLayout>(std::move(layout));
        return TrackResource(Transfers(), data, data.get(),
                             [this, id, view = data.get()](AllocationKey key) noexcept
                             {
                                 ReleaseResource(id);
                                 Meshes.emplace(id, "memory");
                                 TrackedMeshes.emplace(id, TrackedMesh{.Key = key, .Layout = view});
                                 History.MemoryMeshUploads.push_back(id);
                             });
    }

    [[nodiscard]] Result<ResourceCommit> UploadTexture(TextureId id, const TextureInput& input) noexcept override
    {
        History.MemoryTexturePreparations.push_back(id);
        if (Script.FailReplacement == id)
        {
            return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kAssetUploadFailed));
        }
        if (const auto ok = TakeFailure(RendererStage::kScene); !ok)
        {
            return std::unexpected(ok.error());
        }
        const auto content = std::make_shared<std::string>(input.Pixels.size(), char{});
        History.MemoryTextureStorage.emplace_back(content);
        std::memcpy(content->data(), input.Pixels.data(), input.Pixels.size());
        return TrackResource(
            Transfers(), content, nullptr,
            [this, id, view = content.get(), width = input.Width, height = input.Height](AllocationKey key) noexcept
            {
                ReleaseResource(id);
                Allocations.emplace(id, key);
                Textures.emplace(id, *view);
                History.TextureWidth = width;
                History.TextureHeight = height;
                History.MemoryTextureUploads.push_back(id);
            });
    }

    void CancelTransfers() noexcept override { ++History.Cancellations; }

    void PublishOverlay() noexcept override { ++History.OverlayPublications; }

    [[nodiscard]] Status PrepareGeometry(FrameDraw draw) noexcept override
    {
        if (draw.Scene != nullptr)
        {
            for (const auto& record : draw.Scene->Records)
            {
                if (const auto found = TrackedMeshes.find(record.Mesh); found != TrackedMeshes.end())
                {
                    if (const auto recorded = draw.Commands->Record(found->second.Key); !recorded)
                    {
                        return recorded;
                    }
                }
            }
            for (const auto texture : draw.Scene->Materials)
            {
                if (const auto found = Allocations.find(texture); found != Allocations.end())
                {
                    if (const auto recorded = draw.Commands->Record(found->second); !recorded)
                    {
                        return recorded;
                    }
                }
            }
            if (Script.AfterRecord)
            {
                Script.AfterRecord();
            }
        }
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

    struct TrackedMesh
    {
        AllocationKey Key;
        const SceneMeshLayout* Layout;
    };
    std::map<MeshId, TrackedMesh> TrackedMeshes;
    std::map<MeshId, std::string> Meshes;
    std::map<TextureId, AllocationKey> Allocations;
    std::map<TextureId, std::string> Textures;
    BackendControls Script;
    BackendObservations History;
    std::array<std::optional<Error>, static_cast<std::size_t>(RendererStage::kScene) + 1> Failures;
    std::uint64_t DeviceSerial{};
};

class RendererSessionTestAccess final
{
public:
    // Open 在首次创建设备前写入 LastOwner，Close 后仍保留，可检出瞬时打开再关闭。
    [[nodiscard]] static bool EverOpened(const RendererSession& session)
    {
        const std::scoped_lock lock(session.PublicationMutex);
        return session.LastOwner != std::thread::id{};
    }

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
