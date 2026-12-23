#pragma once

#include <Check.h>
#include <LogConfig.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <Result.h>

#include <chrono>
#include <thread>

namespace pg::app::detail
{
inline constexpr auto kSurfaceRetirementRetryDelay = std::chrono::milliseconds{16};

// 调用方在整个关闭过程保活窗口及其事件接收器。
[[nodiscard]] inline Status CloseRendererWithSurface(renderer::RendererSession& session) noexcept
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + log::LogConfig{}.DefaultWait;
    for (;;)
    {
        const auto closed = session.Close();
        if (closed || !renderer::IsSurfaceRetirementPending(closed.error()))
        {
            return closed;
        }
        if (Clock::now() >= deadline)
        {
            // 仍有原生借用，返回将导致宿主析构窗口。
            Fatal("Renderer failed to retire its native surface before shutdown", closed.error());
        }
        std::this_thread::sleep_for(kSurfaceRetirementRetryDelay);
    }
}
} // namespace pg::app::detail
