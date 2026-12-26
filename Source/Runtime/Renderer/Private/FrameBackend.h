#pragma once

#include "NativeSurface.h"
#include "SceneDrawData.h"
#include <string_view>

#include <OverlayDraw.h>
#include <PanguRendererExport.h>
#include <RendererTypes.h>
#include <Result.h>

#include <array>
#include <cstdint>
#include <expected>
#include <memory>

namespace pg::renderer
{
class RendererSession;

namespace detail
{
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
};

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
    // 提交动作持有候选，未提交即析构表示撤销。真实设备接入前拒绝原位替换。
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

private:
    friend class pg::renderer::RendererSession;
    // 会话锁内只提交 CPU 图集状态。驱动调用与 GPU 等待在 PresentImage 完成。
    virtual void PublishOverlay() noexcept {}
    [[nodiscard]] virtual Status WaitForCommandFence(RendererStage stage) noexcept = 0;
    [[nodiscard]] virtual Status PrepareGeometry(FrameDraw draw) noexcept = 0;
    RendererSession* Session{};
};
} // namespace detail
} // namespace pg::renderer
