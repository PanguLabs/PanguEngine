#pragma once
#include "EditorPlay.h"
#include "PlaySnapshot.h"
#include "SceneEditor.h"
#include <AssetIdentityTypes.h>
#include <optional>
#include <span>
#include <string>
namespace pg::app::detail
{
class WindowDriver;
}
namespace pg::editor
{
class PlayInput final
{
public:
    PlayInput(engine::EngineHost& host, app::detail::DesktopInput& desktop, const EditorProject& project)
        : Host(host)
        , Desktop(desktop)
        , Project(project)
    {
    }
    // 与窗口同寿命的驱动须覆盖所有 Play 及其停止重试。
    [[nodiscard]] pg::Status BindDriver(app::detail::WindowDriver& driver);
    [[nodiscard]] pg::Status Start(ScenePlaySession& session, scene::SceneReport& report,
                                   EditorPlay::Clock::time_point now);
    [[nodiscard]] pg::Result<bool> Step(ScenePlaySession& session, EditorPlay::Clock::time_point now)
    {
        if (Starting())
        {
            return false;
        }
        return State.Step(session, now);
    }
    void RequestStop() { State.RequestStop(); }
    [[nodiscard]] bool Starting() const noexcept { return Pending.has_value(); }
    [[nodiscard]] pg::Status ConfirmStartup(const ScenePlaySession& session, bool ready,
                                            std::span<const asset::ProductId> replaced);
    [[nodiscard]] pg::Status FinishStop(ScenePlaySession& session, engine::HostOperationReport& report)
    {
        Pending.reset();
        return State.FinishStop(session, report);
    }
    [[nodiscard]] const std::string& Diagnostic() const noexcept { return Message; }
    void AllowFallbackOnce() noexcept { NextPolicy = PlayPolicy::kAllowFallback; }
    [[nodiscard]] EditorPlay& Play() noexcept { return State; }
    [[nodiscard]] input::ContextId Context() const noexcept { return State.Game ? State.Game->Context() : 0; }
    [[nodiscard]] app::WindowRequests Requests() const
    {
        return State.Game ? State.Game->Requests() : app::WindowRequests{};
    }

private:
    engine::EngineHost& Host;
    app::detail::DesktopInput& Desktop;
    const EditorProject& Project;
    app::detail::WindowDriver* Driver{};
    EditorPlay State;
    std::string Message;
    PlayPolicy NextPolicy{};
    std::optional<PlaySnapshot> Pending;
};
} // namespace pg::editor
