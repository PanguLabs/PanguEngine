#include "EditorPlay.h"
#include "DesktopInput.h"
#include "PlaySnapshot.h"

#include <RendererTypes.h>
#include <Result.h>
#include <SceneDocumentSession.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <ScopeAccess.h>
#include <Window.h>
#include <WorldInput.h>
#include <chrono>
#include <expected>
#include <optional>
#include <utility>

namespace pg::editor
{
pg::Status EditorPlay::Start(ScenePlaySession& session, scene::SceneReport& report, Clock::time_point now,
                             PlaySnapshot& prepared)
{
    const auto requested = session.RequestPlay(std::move(prepared.Recipe), prepared.Revision);
    if (!requested)
    {
        report = {};
        report.Failure = requested.error();
        return requested;
    }
    const auto started = session.PumpPlay(report);
    if (started)
    {
        PlayState = State::kPlaying;
        LastStep = now;
    }
    else if (session.HasPlay())
    {
        PlayState = State::kStopping;
    }
    return started;
}

pg::Status EditorPlay::ProcessRequests()
{
    if (!Game || PlayState != State::kPlaying || CloseState != Close::kNone)
    {
        return {};
    }
    auto* controls = Desktop->Controller();
    if (auto status = controls->Drain(); !status)
    {
        RequestStop();
        return status;
    }
    if (controls->TakeExit())
    {
        RequestStop();
    }
    return {};
}

pg::Result<bool> EditorPlay::Step(ScenePlaySession& session, Clock::time_point now)
{
    if (!Game || PlayState != State::kPlaying || CloseState != Close::kNone)
    {
        return false;
    }
    const auto& game = *Game;
    if (!Desktop->CanAdvance())
    {
        return false;
    }
    if (Desktop->TakeClockReset())
    {
        ResetClock();
    }
    const auto previous = std::exchange(LastStep, now);
    if (!previous || now <= *previous)
    {
        return false;
    }
    const auto world = session.PlayWorld().TryBorrow();
    if (!world)
    {
        RequestStop();
        return std::unexpected(world.error());
    }
    const auto delta = std::chrono::duration<double>(now - *previous).count();
    const auto running =
        app::AdvanceInputSimulation(**world, delta, Desktop->System(), game.Context(), game.Requests());
    if (!running)
    {
        RequestStop();
        return std::unexpected(running.error());
    }
    if (auto status = ProcessRequests(); !status)
    {
        return std::unexpected(status.error());
    }
    if (!*running)
    {
        RequestStop();
    }
    return true;
}

void EditorPlay::RequestStop() noexcept
{
    if (PlayState == State::kPlaying)
    {
        PlayState = State::kStopping;
        ResetClock();
        if (Game)
        {
            Game->BeginStop();
        }
    }
}

void EditorPlay::EndInput()
{
    if (Game)
    {
        Game->FinishStop();
        Game.reset();
    }
}

pg::Status EditorPlay::FinishStop(ScenePlaySession& session, engine::HostOperationReport& report)
{
    RequestStop();
    const auto stopped = session.StopPlay(report);
    if (stopped)
    {
        PlayState = State::kEditing;
        if (Game)
        {
            const auto released = Game->StopStatus();
            EndInput();
            const auto focused = Desktop->Focus(Editor);
            return released ? focused : released;
        }
    }
    return stopped;
}

void EditorPlay::RequestClose(SceneDocumentSession& documents)
{
    if (CloseState != Close::kNone)
    {
        return;
    }
    CloseState = documents.IsDirty() ? Close::kConfirming : Close::kClosing;
    ResetClock();
    if (Game && ConfirmingClose())
    {
        if (!Desktop->Suspend(app::detail::PauseReason::kCloseConfirmation, true) || !Desktop->Focus(Editor))
        {
            RequestStop();
        }
    }
}

void EditorPlay::ResumeEditor()
{
    if (Desktop != nullptr &&
        (!Desktop->Focus(Editor) || !Desktop->Suspend(app::detail::PauseReason::kCloseConfirmation, false)))
    {
        RequestStop();
    }
}

std::expected<void, EditorSaveError> EditorPlay::ResolveClose(SceneDocumentSession& documents, DirtyChoice choice)
{
    if (!ConfirmingClose() || choice == DirtyChoice::kAsk)
    {
        return {};
    }
    CloseState = Close::kNone;
    ResetClock();
    if (choice == DirtyChoice::kCancel)
    {
        ResumeEditor();
        return {};
    }
    if (choice == DirtyChoice::kSave)
    {
        if (const auto saved = documents.Save(); !saved)
        {
            ResumeEditor();
            return saved;
        }
    }
    CloseState = Close::kClosing;
    return {};
}

std::optional<std::expected<void, EditorSaveError>> EditorPlay::ResolveOverlayClose(SceneDocumentSession& documents,
                                                                                    renderer::FrameResult frame,
                                                                                    std::optional<DirtyChoice> choice)
{
    if (CloseState != Close::kConfirming)
    {
        return std::nullopt;
    }
    if (frame != renderer::FrameResult::kPresentRequested)
    {
        // 本帧弹窗未能呈现，丢弃其选择并交给下一轮的原生确认。
        CloseState = Close::kNativeConfirmation;
        return std::nullopt;
    }
    if (choice)
    {
        return ResolveClose(documents, *choice);
    }
    return std::nullopt;
}

std::expected<void, EditorSaveError> EditorPlay::ResolveNativeClose(SceneDocumentSession& documents,
                                                                    const Result<window::DialogChoice>& answer)
{
    if (answer == window::DialogChoice::kSave)
    {
        return ResolveClose(documents, DirtyChoice::kSave);
    }
    if (answer == window::DialogChoice::kDiscard)
    {
        return ResolveClose(documents, DirtyChoice::kDiscard);
    }
    return ResolveClose(documents, DirtyChoice::kCancel);
}
} // namespace pg::editor
