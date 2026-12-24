#pragma once

#include "MobileInputSession.h"

#include <IOSWindow.h>
#include <InputEvent.h>
#include <PanguApplication.h>
#include <RendererTypes.h>
#include <Result.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>

namespace pg::app::detail
{
class IOSFrameLoop final
{
public:
    using Clock = std::chrono::steady_clock;

    explicit IOSFrameLoop(MobileInputSession& inputs)
        : Inputs(&inputs)
    {
    }

    [[nodiscard]] Status SetState(bool resumed, bool drawable, bool focused, const auto& retire)
    {
        const bool runnable = resumed && drawable;
        const auto previous = CurrentGeneration;
        if (!runnable)
        {
            CurrentGeneration = 0;
            PreviousFrame.reset();
        }
        Focused = runnable && focused;

        const auto changed = Inputs->SetState(resumed, drawable, focused);
        if (!runnable && previous != 0)
        {
            const auto retired = retire(previous);
            return changed ? retired : changed;
        }
        if (changed && runnable && previous == 0)
        {
            CurrentGeneration = ++LastGeneration;
        }
        return changed;
    }

    [[nodiscard]] std::uint64_t Generation() const noexcept { return CurrentGeneration; }
    [[nodiscard]] bool ReceivesInput() const noexcept { return CurrentGeneration != 0 && Focused; }

    [[nodiscard]] Status Submit(std::uint64_t generation, const window::ios::Contact& contact,
                                Clock::time_point received)
    {
        if (generation != CurrentGeneration || !ReceivesInput())
        {
            return {};
        }
        input::TouchPhase phase{};
        switch (contact.Kind)
        {
        case window::ios::Phase::kStart:
            phase = input::TouchPhase::kStart;
            break;
        case window::ios::Phase::kMove:
            phase = input::TouchPhase::kMove;
            break;
        case window::ios::Phase::kEnd:
            phase = input::TouchPhase::kEnd;
            break;
        case window::ios::Phase::kCancel:
            phase = input::TouchPhase::kCancel;
            break;
        }
        constexpr input::DeviceId kTouchDevice = 1;
        constexpr input::WindowId kView = 1;
        return Inputs->Submit({
            .Timestamp = received,
            .DeviceId = kTouchDevice,
            .WindowId = kView,
            .Payload =
                input::TouchEvent{
                    .Contact = contact.Id,
                    .Phase = phase,
                    .Position = {.X = contact.X, .Y = contact.Y},
                },
        });
    }

    [[nodiscard]] Result<LoopControl> Tick(std::uint64_t generation, Clock::time_point now, const auto& advance,
                                           const auto& draw)
    {
        if (generation == 0 || generation != CurrentGeneration)
        {
            return LoopControl::kContinue;
        }
        const bool reset = Inputs->TakeClockReset();
        const auto previous = reset ? now : PreviousFrame.value_or(now);
        const auto elapsed = std::max(now - previous, Clock::duration{1});
        PreviousFrame = now;
        const auto running = advance(std::chrono::duration<double>(elapsed).count());
        if (!running)
        {
            return std::unexpected(running.error());
        }
        if (!*running)
        {
            return LoopControl::kStop;
        }
        if (generation != CurrentGeneration)
        {
            return LoopControl::kContinue;
        }

        const auto frame = draw(generation);
        if (!frame && renderer::IsSurfaceRetirementPending(frame.error()))
        {
            PreviousFrame.reset();
            return LoopControl::kContinue;
        }
        return frame;
    }

private:
    MobileInputSession* Inputs;
    std::optional<Clock::time_point> PreviousFrame;
    std::uint64_t CurrentGeneration{};
    std::uint64_t LastGeneration{};
    bool Focused{};
};
} // namespace pg::app::detail
