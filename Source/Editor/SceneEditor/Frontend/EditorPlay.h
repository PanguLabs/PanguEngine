#pragma once

#include <Result.h>
#include <SceneDocumentSession.h>
#include <WorldInput.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace pg::engine
{
struct HostOperationReport;
}

namespace pg::editor
{
class EditorPlay final
{
public:
    using Clock = std::chrono::steady_clock;

    enum class State : std::uint8_t
    {
        kEditing,
        kPlaying,
        kStopping,
    };

    [[nodiscard]] State Mode() const noexcept { return PlayState; }
    [[nodiscard]] bool ConfirmingClose() const noexcept { return CloseState == Close::kConfirming; }
    [[nodiscard]] bool Closing() const noexcept { return CloseState == Close::kClosing; }
    [[nodiscard]] pg::Status Start(ScenePlaySession& session, scene::SceneReport& report, Clock::time_point now);
    // true 表示本次消费了输入。World 请求退出或无法推进时进入停止状态。
    [[nodiscard]] pg::Result<bool> Step(ScenePlaySession& session, Clock::time_point now,
                                        std::span<const app::KeyTransition> keys);
    void ResetClock() noexcept { LastStep.reset(); }
    void RequestStop() noexcept;
    // 主线程结束帧借用并解除渲染绑定之后调用。Busy 时保留停止状态。
    [[nodiscard]] pg::Status FinishStop(ScenePlaySession& session, engine::HostOperationReport& report);

    void RequestClose(SceneDocumentSession& documents);
    [[nodiscard]] std::expected<void, EditorSaveError> ResolveClose(SceneDocumentSession& documents,
                                                                    DirtyChoice choice);

private:
    enum class Close : std::uint8_t
    {
        kNone,
        kConfirming,
        kClosing,
    };

    State PlayState{State::kEditing};
    Close CloseState{Close::kNone};
    std::optional<Clock::time_point> LastStep;
};
} // namespace pg::editor
