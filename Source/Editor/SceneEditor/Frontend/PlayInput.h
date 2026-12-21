#pragma once
#include "EditorPlay.h"
#include "SceneEditor.h"
#include <InputAssets.h>
#include <string>
#include <utility>
namespace pg::app::detail
{
class WindowDriver;
}
namespace pg::editor
{
[[nodiscard]] pg::Result<std::vector<std::byte>> ReadPlayAsset(const EditorProject& project, std::string_view name);
class PlayInput final
{
public:
    PlayInput(engine::EngineHost& host, app::detail::DesktopInput& desktop, const EditorProject& project,
              input::ReadAsset read)
        : Host(host)
        , Desktop(desktop)
        , Project(project)
        , Read(std::move(read))
    {
    }
    // 与窗口同寿命的驱动须覆盖所有 Play 及其停止重试。
    [[nodiscard]] pg::Status BindDriver(app::detail::WindowDriver& driver);
    [[nodiscard]] pg::Status Start(ScenePlaySession& session, scene::SceneReport& report,
                                   EditorPlay::Clock::time_point now);
    [[nodiscard]] pg::Result<bool> Step(ScenePlaySession& session, EditorPlay::Clock::time_point now)
    {
        return State.Step(session, now);
    }
    void RequestStop() { State.RequestStop(); }
    [[nodiscard]] pg::Status FinishStop(ScenePlaySession& session, engine::HostOperationReport& report)
    {
        return State.FinishStop(session, report);
    }
    [[nodiscard]] const std::string& Diagnostic() const noexcept { return Message; }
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
    input::ReadAsset Read;
    app::detail::WindowDriver* Driver{};
    EditorPlay State;
    std::string Message;
};
} // namespace pg::editor