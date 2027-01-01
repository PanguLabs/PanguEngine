#pragma once

#include <OverlayDraw.h>
#include <PanguRendererExport.h>
#include <RenderScene.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneResourceSource.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <thread>

namespace pg::renderer
{
namespace detail
{
class FrameBackend;
class RenderSceneStore;
class SceneReplacement;
class SceneTransfers;
struct FrameDraw;
class RendererSessionFactory;
class RendererSessionTestAccess;
} // namespace detail

class NativeSurface;

class PG_RENDERER_API RendererSession final
{
public:
    ~RendererSession() noexcept;
    RendererSession(const RendererSession&) = delete;
    RendererSession& operator=(const RendererSession&) = delete;
    RendererSession(RendererSession&&) = delete;
    RendererSession& operator=(RendererSession&&) = delete;

    // Open 绑定调用线程。除 RequestDetach 外，其余操作及未关闭会话的销毁均由该线程串行执行。
    [[nodiscard]] Status Open() noexcept;
    [[nodiscard]] Status Open(RendererOpenDesc desc) noexcept;
    // 在会话线程重建设备和当前登记的场景资源。资源失败后可显式重试。
    [[nodiscard]] Status Reopen(RendererOpenDesc desc) noexcept;
    [[nodiscard]] std::optional<Error> RecoveryError() const noexcept;
    [[nodiscard]] std::optional<Error> DeviceLostError() const noexcept;
    // 场景操作由已打开会话的线程串行调用。标识跨设备重开保留，销毁场景或会话时失效。
    [[nodiscard]] Result<SceneId> CreateScene() noexcept;
    [[nodiscard]] Status DestroyScene(SceneId scene) noexcept;
    [[nodiscard]] Result<std::unique_ptr<SceneChange>> PrepareSceneChange(const SceneChangeDesc& desc) noexcept;
    [[nodiscard]] Result<MeshId> LoadMesh(SceneId scene, std::string_view key) noexcept;
    [[nodiscard]] Result<TextureId> LoadTexture(SceneId scene, std::string_view key) noexcept;
    // 同步上传成功后发布新槽，受控重开使用已提交的来源重新取得输入。
    [[nodiscard]] Result<MeshId> LoadMesh(SceneId scene, MeshInput input, SceneSource<MeshInput> source) noexcept;
    [[nodiscard]] Result<TextureId> LoadTexture(SceneId scene, TextureInput input,
                                                SceneSource<TextureInput> source) noexcept;
    [[nodiscard]] Result<MaterialId> CreateMaterial(SceneId scene, TextureId texture) noexcept;
    [[nodiscard]] Result<InstanceId> AddInstance(SceneId scene, const InstanceDesc& desc) noexcept;
    [[nodiscard]] Status UpdateInstance(SceneId scene, InstanceId instance, const InstanceDesc& desc) noexcept;
    [[nodiscard]] Status RemoveInstance(SceneId scene, InstanceId instance) noexcept;
    [[nodiscard]] Status SetSceneSyncComplete(SceneId scene, bool complete) noexcept;
    // 仅清理逻辑实例。设备关闭后仍由最后一次 Open 的线程调用。
    [[nodiscard]] Status RetireSceneInstances(SceneId scene, std::span<const InstanceId> instances) noexcept;
    // 清理所属场景资源。已失效的标识视为已清理，仍有使用者时返回 Busy。
    [[nodiscard]] Status RetireSceneResource(SceneId scene, MeshId mesh) noexcept;
    [[nodiscard]] Status RetireSceneResource(SceneId scene, TextureId texture) noexcept;
    [[nodiscard]] Status RetireSceneResource(SceneId scene, MaterialId material) noexcept;
    [[nodiscard]] Status Release(SceneId scene, MeshId mesh) noexcept;
    [[nodiscard]] Status Release(SceneId scene, TextureId texture) noexcept;
    [[nodiscard]] Status Release(SceneId scene, MaterialId material) noexcept;
    // 由 Application 为每次尝试分配新代次。挂接成功或回滚报告队列等待失败时，保活窗口至退役完成。
    [[nodiscard]] Status Attach(SurfaceId id, NativeSurface surface, PixelSize size) noexcept;
    // 会话线程同步解除指定代次的窗口借用。队列等待失败时保留借用，调用方可以重试。
    [[nodiscard]] Status Detach(SurfaceId id) noexcept;
    void RequestDetach(SurfaceId id) noexcept;
    [[nodiscard]] Status SetPaused(bool paused) noexcept;
    [[nodiscard]] Result<FrameResult> PresentScene(SceneId scene, const RenderView& view,
                                                   LinearColor clearColor) noexcept;
    // right 有值时按左右各半并排绘制两个正交场景，资源仍按各自 SceneId 绑定。
    // 仅在 kPresentRequested 后确认整批图集请求。部分同步的场景以 clearColor 为背景绘制 UI。
    [[nodiscard]] Result<FrameResult> PresentOverlay(std::optional<SceneId> scene, const RenderView& view,
                                                     LinearColor clearColor, const OverlayDraw& overlay,
                                                     std::optional<SceneId> right = {}) noexcept;
    // 会话线程查询。设备重开后为新值，调用者需要重新创建图集。
    [[nodiscard]] std::uint64_t OverlayDeviceGeneration() const noexcept;
    [[nodiscard]] Result<FrameResult> Present(LinearColor color) noexcept;
    [[nodiscard]] Result<FrameResult> PresentIndexedMesh(LinearColor clearColor) noexcept;
    [[nodiscard]] Result<FrameResult> PresentIndexedMesh(LinearColor clearColor,
                                                         const MeshTransform& transform) noexcept;
    [[nodiscard]] Result<FrameResult> PresentTriangle(LinearColor clearColor,
                                                      const std::array<TriangleVertex, 3>& vertices) noexcept;
    // 会话线程同步清理并释放进程占用，返回已记录的首个错误。完成关闭后场景及资源引用失效。
    // 队列等待失败或上传未排空时保留进程占用，须重试关闭再销毁会话和窗口。
    [[nodiscard]] Status Close() noexcept;

private:
    friend class detail::FrameBackend;
    friend class detail::RendererSessionFactory;
    friend class detail::RendererSessionTestAccess;
    friend class detail::SceneReplacement;
    explicit RendererSession(std::unique_ptr<detail::FrameBackend> backend) noexcept;

    enum class SessionState : std::uint8_t
    {
        kClosed,
        kOpen,
        kRecoveryPaused,
        kDeviceLost,
        kDeviceLostClosed,
        kClosing,
    };

    enum class AttachmentState : std::uint8_t
    {
        kNone,
        kZeroSize,
        kAttached,
    };

    enum class SubmissionState : std::uint8_t
    {
        kIdle,
        kAdmitted,
        kRevoked,
        kAdmittedThenRevoked,
    };

    [[nodiscard]] std::thread::id OwnerThread() const noexcept;
    void SetOwner(std::thread::id owner) noexcept;
    [[nodiscard]] bool IsDetachRequested() const noexcept;
    [[nodiscard]] bool TryAdmitSubmission() noexcept;
    void FinishSubmission() noexcept;
    [[nodiscard]] Status OpenDevice(RendererOpenDesc desc) noexcept;
    template <typename Id, typename Register, typename Load>
    [[nodiscard]] Result<Id> LoadSceneFile(SceneId scene, std::string_view key, std::string_view prefix,
                                           Register registerFile, Load load) noexcept;
    [[nodiscard]] Status CanOperate(RendererStage stage) const noexcept;
    template <typename Id>
    [[nodiscard]] Status RetireResource(SceneId scene, Id id) noexcept;
    [[nodiscard]] Error ObserveDeviceError(Error error) noexcept;
    [[nodiscard]] Status CanRender(RendererStage stage) const noexcept;
    [[nodiscard]] Result<FrameResult> PresentFrame(LinearColor color, detail::FrameDraw draw) noexcept;
    [[nodiscard]] Status RetireAttachment() noexcept;
    [[nodiscard]] Status CloseDevice() noexcept;
    [[nodiscard]] Result<FrameResult> RetireForReattach() noexcept;
    [[nodiscard]] Result<FrameResult> FailFrame(Error error) noexcept;
    void SetActiveSurface(SurfaceId id) noexcept;

    std::unique_ptr<detail::SceneTransfers> Transfers;
    std::unique_ptr<detail::FrameBackend> Backend;
    std::unique_ptr<detail::RenderSceneStore> Scenes;
    std::optional<Error> FirstCloseError;
    SessionState State = SessionState::kClosed;
    AttachmentState Attachment = AttachmentState::kNone;
    PixelSize AttachmentSize{};
    std::uint64_t OverlayGeneration{};
    std::map<OverlayTextureId, PixelSize> OverlayAtlasSizes;
    bool Paused{};
    bool HasIndexedMesh{};
    bool ClosingSession{};

    mutable std::mutex PublicationMutex;
    std::thread::id Owner;
    std::thread::id LastOwner;
    SurfaceId ActiveSurface;
    SubmissionState Submission = SubmissionState::kIdle;
};
} // namespace pg::renderer
