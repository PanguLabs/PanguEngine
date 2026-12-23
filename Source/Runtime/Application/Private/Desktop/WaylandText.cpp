#include "DesktopDevice.h"
#include "DesktopEvents.h"
#include "NativeView.h"
#include <InputEvent.h>
#include <Window.h>
#include <chrono>
#include <memory>
#include <utility>

namespace pg::app::detail
{
void DesktopEvents::OnTextInputReset(const window::Metrics& actual)
{
    TextSession.reset();
    ClearPreedit(actual);
}

void DesktopEvents::AppendText(input::EventPayload payload, const window::Metrics& metrics)
{
    if (!TextSession)
    {
        TextSession = std::make_shared<const TextInputSession>();
    }
    Push(DesktopTextEvent{
        .Sample =
            {
                .Timestamp = std::chrono::steady_clock::now(),
                .DeviceId = kKeyboardDevice,
                .WindowId = metrics.Id,
                .Payload = std::move(payload),
            },
        .Session = TextSession,
    });
}

void DesktopEvents::ClearPreedit(const window::Metrics& actual)
{
    if (std::exchange(State.Composing, false))
    {
        const input::TextCompositionEvent clearedText;
        const input::TextSelectionEvent clearedSelection;
        AppendText(clearedText, actual);
        AppendText(clearedSelection, actual);
    }
}

void DesktopEvents::OnText(const window::detail::TextBatch& batch, const window::Metrics& metrics)
{
    if (!State.Focused || State.Suspended)
    {
        return;
    }
    if (!batch.Commit.empty() || batch.Preedit.empty())
    {
        ClearPreedit(metrics);
    }
    if (!batch.Commit.empty())
    {
        AppendText(input::TextCommitEvent{.Text = batch.Commit}, metrics);
    }
    if (!batch.Preedit.empty())
    {
        State.CancelRepeat();
        State.Composing = true;
        AppendText(input::TextCompositionEvent{.Text = batch.Preedit}, metrics);
        AppendText(input::TextSelectionEvent{.Anchor = batch.Anchor, .Caret = batch.Caret}, metrics);
    }
}
} // namespace pg::app::detail
