#pragma once
#include "GameInput.h"

#include <RendererTypes.h>
#include <Result.h>
#include <SceneDocumentSession.h>
#include <Window.h>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>

namespace pg::engine
{
struct HostOperationReport;
}

namespace pg::app::detail
{
class DesktopInput;
}
namespace pg::editor
{
struct PlaySnapshot;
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
    [[nodiscard]] bool ConfirmingClose() const noexcept
    {
        return CloseState == Close::kConfirming || NeedsNativeClose();
    }
    [[nodiscard]] bool NeedsNativeClose() const noexcept { return CloseState == Close::kNativeConfirmation; }
    [[nodiscard]] bool Closing() const noexcept { return CloseState == Close::kClosing; }
    // 事件路由结束后执行，即使本帧没有 drawable 或模拟步。
    [[nodiscard]] pg::Status ProcessRequests();
    [[nodiscard]] pg::Result<bool> Step(ScenePlaySession& session, Clock::time_point now);
    void ResetClock() noexcept { LastStep.reset(); }
    void RequestStop() noexcept;
    // 主线程结束帧借用并解除渲染绑定之后调用。Busy 时保留停止状态。
    [[nodiscard]] pg::Status FinishStop(ScenePlaySession& session, engine::HostOperationReport& report);

    void RequestClose(SceneDocumentSession& documents);
    [[nodiscard]] std::expected<void, EditorSaveError> ResolveClose(SceneDocumentSession& documents,
                                                                    DirtyChoice choice);
    [[nodiscard]] std::optional<std::expected<void, EditorSaveError>>
    ResolveOverlayClose(SceneDocumentSession& documents, renderer::FrameResult frame,
                        std::optional<DirtyChoice> choice);
    [[nodiscard]] std::expected<void, EditorSaveError> ResolveNativeClose(SceneDocumentSession& documents,
                                                                          const Result<window::DialogChoice>& answer);

private:
    friend class PlayInput;
    [[nodiscard]] pg::Status Start(ScenePlaySession& session, scene::SceneReport& report, Clock::time_point now,
                                   PlaySnapshot& prepared);
    void EndInput();
    void ResumeEditor();
    enum class Close : std::uint8_t
    {
        kNone,
        kConfirming,
        kNativeConfirmation,
        kClosing,
    };

    State PlayState{State::kEditing};
    Close CloseState{Close::kNone};
    std::optional<Clock::time_point> LastStep;
    app::detail::DesktopInput* Desktop{};
    input::ContextId Editor{};
    std::optional<app::detail::GameInput> Game;
};
} // namespace pg::editor
