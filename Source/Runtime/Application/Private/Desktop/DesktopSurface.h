#pragma once
#include "NativeSurface.h"
#include <PanguApplicationExport.h>
#include <RendererTypes.h>
#include <Result.h>
#include <cstdint>
#include <functional>
#include <optional>

namespace pg::renderer
{
class RendererSession;
}

namespace pg::app::detail
{
class RequestQueue;

struct Drawable
{
    renderer::NativeSurface Surface;
    renderer::PixelSize Size;
    bool OutsideOutputs{};
};

// 仅在 Renderer 会话线程使用。宿主须在释放原生窗口前成功退休或关闭会话。
class PG_APPLICATION_API DesktopSurface final
{
public:
    using Detach = std::function<Status(renderer::SurfaceId)>;
    explicit DesktopSurface(renderer::RendererSession& session, Detach detach = {}) noexcept;
    DesktopSurface(const DesktopSurface&) = delete;
    DesktopSurface& operator=(const DesktopSurface&) = delete;
    DesktopSurface(DesktopSurface&&) = delete;
    DesktopSurface& operator=(DesktopSurface&&) = delete;
    ~DesktopSurface() = default;

    // 在本轮平台确认派发后同步实际像素。零尺寸只暂停，不结束原生代次。
    [[nodiscard]] Status Sync(const Drawable& drawable, std::uint64_t nativeGeneration) noexcept;
    [[nodiscard]] Status Retire() noexcept;
    // 原生释放通知封存该代次，迟到的尺寸不能重新挂接。
    [[nodiscard]] Status Retire(std::uint64_t nativeGeneration) noexcept;
    // 只有关闭获准且已同步解除渲染借用，才允许宿主销毁窗口。
    [[nodiscard]] Status TryClose(bool accepted, const std::function<Status()>& destroyWindow);
    [[nodiscard]] Status Reopen(renderer::RendererOpenDesc desc) noexcept;
    void OnFrame(renderer::FrameResult result) noexcept;
    [[nodiscard]] renderer::SurfaceId Attached() const noexcept;
    // 在输入会话绑定后调用。队列销毁前先传 nullptr 解除借用。
    void BindRequests(RequestQueue* requests) noexcept;

private:
    void Invalidate() noexcept;
    void Publish() const noexcept;
    renderer::RendererSession* Session;
    Detach DetachSurface;
    RequestQueue* Requests{};
    std::optional<Drawable> Current;
    std::uint64_t Attempt{};
    std::uint64_t NativeGeneration{};
    std::uint64_t AttachedGeneration{};
    bool Released{};
    bool Paused{};
    bool AttachRollbackPending{};
};
} // namespace pg::app::detail
