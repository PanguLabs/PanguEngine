#include "DesktopSurface.h"
#include "RequestQueue.h"
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <type_traits>
#include <utility>
#include <variant>

namespace pg::app::detail
{
namespace
{
bool SameHandle(const renderer::NativeSurface& left, const renderer::NativeSurface& right) noexcept
{
    return std::visit(
        [&](const auto& handle)
        {
            const auto* other = std::get_if<std::decay_t<decltype(handle)>>(&right.Handle());
            if (!other)
            {
                return false;
            }
            if constexpr (requires { handle.Window; })
            {
                return handle.Window == other->Window;
            }
            else if constexpr (requires { handle.Display; })
            {
                return handle.Display == other->Display && handle.Surface == other->Surface;
            }
            else
            {
                return handle.View == other->View && handle.Layer == other->Layer;
            }
        },
        left.Handle());
}
} // namespace

DesktopSurface::DesktopSurface(renderer::RendererSession& session, Detach detach) noexcept
    : Session(&session)
    , DetachSurface(std::move(detach))
{
}

renderer::SurfaceId DesktopSurface::Attached() const noexcept { return renderer::SurfaceId{Current ? Attempt : 0}; }

void DesktopSurface::BindRequests(RequestQueue* requests) noexcept
{
    Requests = requests;
    Publish();
}

void DesktopSurface::Publish() const noexcept
{
    if (Requests != nullptr)
    {
        auto policy = Requests->CurrentPolicy();
        policy.SurfaceGeneration = Attached().IsValid() ? Attempt : 0;
        Requests->Update(policy);
    }
}

void DesktopSurface::Invalidate() noexcept
{
    Current.reset();
    AttachRollbackPending = false;
    Publish();
}

Status DesktopSurface::Retire() noexcept
{
    if (!Current)
    {
        return {};
    }
    const auto status = DetachSurface ? DetachSurface(Attached()) : Session->Detach(Attached());
    if (status)
    {
        Invalidate();
    }
    return status;
}

Status DesktopSurface::Retire(std::uint64_t nativeGeneration) noexcept
{
    if (nativeGeneration < NativeGeneration)
    {
        return {};
    }
    NativeGeneration = nativeGeneration;
    Released = true;
    if (Current && !Paused)
    {
        if (const auto paused = Session->SetPaused(true); !paused)
        {
            return paused;
        }
        Paused = true;
    }
    return Retire();
}

Status DesktopSurface::Sync(const Drawable& drawable, std::uint64_t nativeGeneration) noexcept
{
    if (nativeGeneration < NativeGeneration || (Released && nativeGeneration == NativeGeneration))
    {
        return {};
    }
    // 即使回收返回 Busy，后续也只能接受新代次的事件，旧绑定仍需保活到重试成功。
    NativeGeneration = nativeGeneration;
    Released = false;
    const auto size = drawable.Size;
    const bool minimized = size.Width == 0 || size.Height == 0;
    if (minimized && !Paused)
    {
        if (auto result = Session->SetPaused(true); !result)
        {
            return result;
        }
        Paused = true;
    }
    if (Current && !AttachRollbackPending && !Paused && AttachedGeneration == nativeGeneration &&
        SameHandle(Current->Surface, drawable.Surface) && Current->Size.Width == size.Width &&
        Current->Size.Height == size.Height)
    {
        return {};
    }
    if (auto retired = Retire(); !retired)
    {
        return retired;
    }
    if (minimized)
    {
        return {};
    }
    if (Paused)
    {
        if (auto result = Session->SetPaused(false); !result)
        {
            return result;
        }
        Paused = false;
    }
    if (Attempt == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(
            renderer::MakeRendererError(renderer::RendererStage::kAttach, renderer::RendererError::kInvalidSurface));
    }
    if (auto result = Session->Attach(renderer::SurfaceId{++Attempt}, drawable.Surface, size); !result)
    {
        if (renderer::IsSurfaceRetirementPending(result.error()))
        {
            // 失败的挂接仍持有原生窗口。下一次同步先退役这个代次。
            Current = drawable;
            AttachedGeneration = nativeGeneration;
            AttachRollbackPending = true;
            Publish();
        }
        return result;
    }
    AttachedGeneration = nativeGeneration;
    Current = drawable;
    Publish();
    return {};
}

void DesktopSurface::OnFrame(renderer::FrameResult result) noexcept
{
    if (result == renderer::FrameResult::kReattach)
    {
        Invalidate();
    }
}

Status DesktopSurface::TryClose(bool accepted, const std::function<Status()>& destroyWindow)
{
    if (!accepted)
    {
        return {};
    }
    if (auto retired = Retire(); !retired)
    {
        return retired;
    }
    return destroyWindow();
}

Status DesktopSurface::Reopen(renderer::RendererOpenDesc desc) noexcept
{
    // Reopen 可能在释放旧绑定之前失败，先取得明确的退休结果再重建设备。
    if (auto retired = Retire(); !retired)
    {
        return retired;
    }
    Paused = false;
    return Session->Reopen(std::move(desc));
}
} // namespace pg::app::detail
