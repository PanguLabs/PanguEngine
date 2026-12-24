#pragma once

#include "WindowControl.h"
#include <Result.h>
#include <Window.h>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <optional>

namespace pg::window::detail
{
// 捕获由 AppKit 应用内事件分派提供，需要当前窗口能接收事件。
[[nodiscard]] inline Status SetLocalCapture(Metrics& metrics, bool enabled, bool available)
{
    if (enabled && (!available || !metrics.Focused || metrics.Minimized))
    {
        return Fail(Failure::kNative);
    }
    metrics.Captured = enabled;
    return {};
}

[[nodiscard]] Status SetRelativeMode(Metrics& metrics, bool enabled, bool available, auto&& associate)
{
    if (enabled == metrics.Relative)
    {
        return {};
    }
    if ((enabled && (!available || !metrics.Focused || metrics.Minimized)) || !associate(!enabled))
    {
        return Fail(Failure::kNative);
    }
    metrics.Relative = enabled;
    return {};
}

enum class PointerReleaseScope : std::uint8_t
{
    kRelative,
    kAll,
};

struct PendingPointerRelease
{
    std::optional<PointerReleaseScope> Scope;

    void Request(PointerReleaseScope scope) noexcept
    {
        if (!Scope || scope == PointerReleaseScope::kAll)
        {
            Scope = scope;
        }
    }

    [[nodiscard]] bool Try(WindowControl& window, bool& cursorVisible, auto&& associate, auto&& onRelease,
                           bool closing = false)
    {
        if (!Scope)
        {
            return true;
        }
        auto& metrics = window.Actual;
        const bool releaseCapture = *Scope == PointerReleaseScope::kAll;
        const bool lost = releaseCapture && !closing && (metrics.Relative || metrics.Captured);
        if (const auto released = SetRelativeMode(metrics, false, false, associate); !released)
        {
            return false;
        }
        if (releaseCapture)
        {
            metrics.Captured = false;
        }
        cursorVisible = true;
        *this = {};
        onRelease(lost);
        if (lost)
        {
            window.Notify(EventKind::kCaptureLost);
        }
        return true;
    }

    [[nodiscard]] Status ReleaseRelativeNow(WindowControl& window, bool& cursorVisible, auto&& associate,
                                            auto&& onRelease) const
    {
        if (Scope)
        {
            return Fail(Failure::kBusy);
        }
        PendingPointerRelease request{.Scope = PointerReleaseScope::kRelative};
        return request.Try(window, cursorVisible, associate, onRelease) ? Status{} : Fail(Failure::kNative);
    }
};

inline constexpr int kClosePointerAttempts = 6;

[[nodiscard]] bool RetryPointerWithinBudget(auto&& recover, auto&& pause)
{
    for (int attempt = 0; attempt < kClosePointerAttempts; ++attempt)
    {
        if (attempt != 0)
        {
            pause();
        }
        if (recover())
        {
            return true;
        }
    }
    return false;
}

class DetachedPointerRecovery
{
public:
    void Take() noexcept { Pending.store(true); }
    [[nodiscard]] bool NeedsRecovery() const noexcept { return Pending.load(); }

    [[nodiscard]] bool Try(auto&& associate)
    {
        if (!NeedsRecovery())
        {
            return true;
        }
        if (!associate(true))
        {
            return false;
        }
        Pending.store(false);
        return true;
    }

private:
    std::atomic_bool Pending{false};
};

enum class PointerPhase : std::uint8_t
{
    kUntracked,
    kDown,
    kDrag,
    kUp,
};

class ContentDrag
{
public:
    [[nodiscard]] bool Continues(PointerPhase phase, std::uint32_t button) const
    {
        return (phase == PointerPhase::kDrag || phase == PointerPhase::kUp) && button < Buttons.size() &&
               Buttons.test(button);
    }

    [[nodiscard]] bool Accept(PointerPhase phase, std::uint32_t button, bool inside)
    {
        if (phase == PointerPhase::kUntracked)
        {
            return inside;
        }
        if (phase == PointerPhase::kDown && inside && button < Buttons.size())
        {
            Buttons.set(button);
            return true;
        }
        if (!Continues(phase, button))
        {
            return false;
        }
        if (phase == PointerPhase::kUp)
        {
            Buttons.reset(button);
        }
        return true;
    }

    void Reset() noexcept { Buttons.reset(); }

private:
    std::bitset<5> Buttons;
};
} // namespace pg::window::detail
