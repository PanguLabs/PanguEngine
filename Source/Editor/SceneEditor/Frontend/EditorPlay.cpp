#include "EditorPlay.h"

#include <Result.h>
#include <SceneDocumentSession.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <ScopeAccess.h>
#include <WorldInput.h>
#include <chrono>
#include <expected>
#include <span>
#include <utility>

namespace pg::editor
{
pg::Status EditorPlay::Start(ScenePlaySession& session, scene::SceneReport& report, Clock::time_point now)
{
    const auto requested = session.RequestPlay();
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

pg::Result<bool> EditorPlay::Step(ScenePlaySession& session, Clock::time_point now,
                                  std::span<const app::KeyTransition> keys)
{
    if (PlayState != State::kPlaying || CloseState != Close::kNone)
    {
        return false;
    }
    const auto previous = std::exchange(LastStep, now);
    if (!previous || now <= *previous)
    {
        return false;
    }
    const auto world = session.PlayWorld().TryBorrow();
    const auto running =
        world ? app::AdvanceSimulation(**world, std::chrono::duration<double>(now - *previous).count(), keys)
              : pg::Result<bool>{std::unexpected(world.error())};
    if (!running)
    {
        RequestStop();
        return std::unexpected(running.error());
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
    }
}

pg::Status EditorPlay::FinishStop(ScenePlaySession& session, engine::HostOperationReport& report)
{
    const auto stopped = session.StopPlay(report);
    if (stopped)
    {
        PlayState = State::kEditing;
    }
    return stopped;
}

void EditorPlay::RequestClose(SceneDocumentSession& documents)
{
    if (CloseState != Close::kNone)
    {
        return;
    }
    const auto* workspace = documents.Workspace();
    CloseState = workspace != nullptr && workspace->IsDirty(documents.Root()) ? Close::kConfirming : Close::kClosing;
    ResetClock();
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
        return {};
    }
    if (choice == DirtyChoice::kSave)
    {
        if (const auto saved = documents.Save(); !saved)
        {
            return saved;
        }
    }
    CloseState = Close::kClosing;
    return {};
}
} // namespace pg::editor
