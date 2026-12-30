#pragma once

#include "NativeSurface.h"
#include "SceneDrawData.h"
#include <string_view>

#include <OverlayDraw.h>
#include <PanguRendererExport.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneResourceSource.h>

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>

namespace pg::renderer
{
class RendererSession;

namespace detail
{
class FrameCommands;
class SceneTransfers;
struct AllocationKey;

enum class AcquireResult : std::uint8_t
{
    kReady,
    kSkipped,
    kReattach,
};

enum class PresentResult : std::uint8_t
{
    kRequested,
    kReattach,
    kOverlayReadyToPublish,
};

struct FrameDraw
{
    const std::array<TriangleVertex, 3>* Triangle{};
    bool Indexed{};
    const MeshTransform* Transform{};
    const SceneDrawData* Scene{};
    const OverlayDraw* Overlay{};
    // 只在本次 PresentFrame 内借用。成功交付队列后立即登记，不能等 Present 返回。
    FrameCommands* Commands{};
};

class PreparedResource
{
public:
    PreparedResource() = default;
    PreparedResource(const PreparedResource&) = delete;
    PreparedResource& operator=(const PreparedResource&) = delete;
    PreparedResource(PreparedResource&&) = delete;
    PreparedResource& operator=(PreparedResource&&) = delete;
    virtual ~PreparedResource() = default;
    [[nodiscard]] virtual const SceneMeshLayout* Layout() const noexcept = 0;
    virtual void Commit() noexcept = 0;
};
using ResourceCommit = std::unique_ptr<PreparedResource>;

// 设备代次关闭后候选仍可被上层持有。只有分配仍受保护时才允许访问布局或调用后端。
[[nodiscard]] PG_RENDERER_API Result<ResourceCommit> TrackResource(SceneTransfers& transfers, InputPin allocation,
                                                                   const SceneMeshLayout* layout,
                                                                   std::function<void(AllocationKey)> publish) noexcept;

class FrameBackend
{
public:
    virtual ~FrameBackend() = default;
    FrameBackend(const FrameBackend&) = delete;
    FrameBackend& operator=(const FrameBackend&) = delete;
    FrameBackend(FrameBackend&&) = delete;
    FrameBackend& operator=(FrameBackend&&) = delete;

    [[nodiscard]] virtual Status Open(RendererOpenDesc desc) noexcept = 0;
    // 仅在通用错误码不足以定位原因时补充静态文本，由资源请求边界统一报告。
    [[nodiscard]] virtual Status LoadMeshResource(MeshId id, std::string_view member,
                                                  std::string_view& failureDetail) noexcept = 0;
    [[nodiscard]] virtual Status LoadTextureResource(TextureId id, std::string_view member,
                                                     std::string_view& failureDetail) noexcept = 0;
    [[nodiscard]] PG_RENDERER_API Result<ResourceCommit> PrepareMesh(MeshId id, MeshInput input) noexcept;
    [[nodiscard]] PG_RENDERER_API Result<ResourceCommit> PrepareTexture(TextureId id, TextureInput input) noexcept;
    // 旧文件替换仍由支持此入口的后端实现。
    struct PreparedTexture
    {
        PreparedTexture() = default;
        PreparedTexture(const PreparedTexture&) = delete;
        PreparedTexture& operator=(const PreparedTexture&) = delete;
        PreparedTexture(PreparedTexture&&) = delete;
        PreparedTexture& operator=(PreparedTexture&&) = delete;
        virtual ~PreparedTexture() = default;
        virtual void Commit() noexcept = 0;
    };
    using TextureCommit = std::unique_ptr<PreparedTexture>;
    [[nodiscard]] virtual Result<TextureCommit> PrepareTextureReplacement(TextureId /*id*/,
                                                                          std::string_view /*member*/) noexcept
    {
        return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kInvalidState));
    }
    [[nodiscard]] virtual const SceneMeshLayout& MeshLayout(MeshId id) const noexcept = 0;
    virtual void ReleaseResource(MeshId id) noexcept = 0;
    virtual void ReleaseResource(TextureId id) noexcept = 0;
    [[nodiscard]] virtual Status Attach(NativeSurface surface, PixelSize size) noexcept = 0;
    // 场景描述符及映射缓冲在上一帧命令完成后才能复用。等待期间也可能丢失设备。
    [[nodiscard]] Status PrepareDraw(FrameDraw draw) noexcept
    {
        if (const auto health = CheckDevice(RendererStage::kSubmit); !health)
        {
            return health;
        }
        if ((draw.Scene != nullptr && !draw.Scene->Records.empty()) || draw.Overlay != nullptr)
        {
            if (const auto waited = WaitForCommandFence(RendererStage::kSubmit); !waited)
            {
                return waited;
            }
            if (const auto health = CheckDevice(RendererStage::kSubmit); !health)
            {
                return health;
            }
        }
        return PrepareGeometry(draw);
    }
    // 取图结果返回会话后，由会话检查撤销并决定是否提交。
    [[nodiscard]] virtual Result<AcquireResult> Acquire() noexcept = 0;
    // 会话与撤销在同一个同步点仲裁。取得授权即成为在途提交，撤销发布不等待驱动调用。
    // 平台适配器在退休确认之前须保持 NativeSurface 有效。
    // 动态顶点仅在提交期间借用；静态顶点来自当前设备。
    [[nodiscard]] virtual Status Submit(LinearColor color, FrameDraw draw) noexcept = 0;
    // 查询原生设备状态。观察到设备丢失后，退役路径跳过队列等待。
    [[nodiscard]] virtual Status CheckDevice(RendererStage stage) noexcept = 0;
    [[nodiscard]] virtual Result<PresentResult> PresentImage() noexcept = 0;
    // 队列未确认空闲时保留挂接并返回可重试错误。设备丢失时完成退役并报告错误。
    [[nodiscard]] virtual Status RetireSurface() noexcept = 0;
    // 始终完成后端销毁。返回值报告清理期间首次观察到的设备丢失。
    [[nodiscard]] virtual Status Close() noexcept = 0;

protected:
    FrameBackend() noexcept = default;
    [[nodiscard]] PG_RENDERER_API bool IsDetachRequested() const noexcept;
    [[nodiscard]] PG_RENDERER_API SurfaceId CurrentSurfaceId() const noexcept;
    [[nodiscard]] PG_RENDERER_API SceneTransfers& Transfers() noexcept;

private:
    friend class pg::renderer::RendererSession;
    // 输入已校验并登记保护。两个后端都在返回前读完，候选只持设备分配。
    [[nodiscard]] virtual Result<ResourceCommit> UploadMesh(MeshId id, const MeshInput& input,
                                                            SceneMeshLayout layout) noexcept = 0;
    [[nodiscard]] virtual Result<ResourceCommit> UploadTexture(TextureId id, const TextureInput& input) noexcept = 0;
    // 会话锁内只提交 CPU 图集状态。驱动调用与 GPU 等待在 PresentImage 完成。
    virtual void PublishOverlay() noexcept {}
    // 关闭或受控重开时停止设备工作，须可重试。发出撤销不代表读取结束。
    virtual void CancelTransfers() noexcept {}
    [[nodiscard]] virtual Status WaitForCommandFence(RendererStage stage) noexcept = 0;
    [[nodiscard]] virtual Status PrepareGeometry(FrameDraw draw) noexcept = 0;
    RendererSession* Session{};
};
} // namespace detail
} // namespace pg::renderer
