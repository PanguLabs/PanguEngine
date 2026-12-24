#pragma once

#include <Window.h>
#include <cstdio>
#include <utility>

namespace pg::window::detail
{
enum class Failure : std::uint8_t
{
    kWrongThread = 1,
    kBusy,
    kClosed,
    kInvalidArgument,
    kNative,
    kSizeOverflow,
    kUnsupported,
    kPointerRecovery,
};

[[nodiscard]] inline std::unexpected<Error> Fail(Failure code) noexcept
{
    constexpr auto kDomain = ErrorDomainId::Constant<0x70672e6d6163ULL>();
    return std::unexpected(Error{kDomain, static_cast<std::uint32_t>(code)});
}

struct WindowControl
{
    struct ModeRequest
    {
        std::optional<std::uint64_t> Token;
        Mode Target{};
        bool Initial{};
    };

    EventSink* Sink{};
    Metrics Actual;
    Status DispatchResult;
    std::optional<ModeRequest> PendingMode;
    bool InCallback{};
    bool InModalDialog{};

    void Record(Status result) noexcept
    {
        if (DispatchResult && !result)
        {
            DispatchResult = result;
        }
    }

    [[nodiscard]] Status TakeResult() noexcept { return std::exchange(DispatchResult, {}); }

    void Notify(EventKind kind, std::optional<Confirmation> acknowledgement = std::nullopt)
    {
        if (Sink == nullptr || InCallback)
        {
            return;
        }
        InCallback = true;
        Record(Sink->OnWindow({
            .NativeGeneration = Actual.Id,
            .Actual = Actual,
            .Kind = kind,
            .Timestamp = std::chrono::steady_clock::now(),
            .Ack = acknowledgement,
        }));
        InCallback = false;
    }

    void RequestClose()
    {
        if (!InModalDialog)
        {
            Notify(EventKind::kCloseRequested);
        }
    }

    void CompleteControl(std::uint64_t token, Status result, Outcome outcome = Outcome::kSucceeded)
    {
        if (token == 0)
        {
            Record(result);
            return;
        }
        if ((!result && outcome != Outcome::kUnsupported) || !DispatchResult)
        {
            outcome = Outcome::kFailed;
        }
        Notify(EventKind::kConfirmation, Confirmation{.Token = token, .Actual = Actual, .Outcome = outcome});
    }

    [[nodiscard]] bool BeginModeChange(std::uint64_t token, Mode target)
    {
        // AppKit 一次只处理一轮全屏切换，反向请求等待原回执后重试。
        if (PendingMode)
        {
            CompleteControl(token, Fail(Failure::kBusy));
            return false;
        }
        if (target != Mode::kWindowed && target != Mode::kBorderless)
        {
            CompleteControl(token, Fail(Failure::kInvalidArgument));
            return false;
        }
        if (target == Actual.Display)
        {
            CompleteControl(token, {});
            return false;
        }
        PendingMode = ModeRequest{.Token = token, .Target = target};
        return true;
    }

    void BeginInitialFullscreen()
    {
        PendingMode = ModeRequest{.Token = std::nullopt, .Target = Mode::kBorderless, .Initial = true};
    }

    void FinishModeChange(Mode target, Mode observed, Status result, Outcome outcome = Outcome::kSucceeded)
    {
        if (!PendingMode || PendingMode->Target != target)
        {
            return;
        }
        const auto request = *PendingMode;
        PendingMode.reset();
        if (Actual.Display != observed)
        {
            Actual.Display = observed;
            Notify(EventKind::kResized);
        }
        if (result && observed != target)
        {
            result = Fail(Failure::kNative);
        }
        if (request.Initial)
        {
            // 启动模式是可回退的偏好，窗口已可用时保留现有窗口。
            if (!result)
            {
                std::fputs(outcome == Outcome::kUnsupported ? "Pangu Window (macOS): 启动全屏不可用，保留当前窗口。\n"
                                                            : "Pangu Window (macOS): 启动全屏失败，保留当前窗口。\n",
                           stderr);
            }
        }
        else if (const auto token = request.Token)
        {
            CompleteControl(*token, result, outcome);
        }
    }
};
} // namespace pg::window::detail
