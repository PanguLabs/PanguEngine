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
    if (actual.Id >= InputGeneration)
    {
        // 已出队的提交和正在显示的组合共用令牌，一起结束当前会话。
        TextSession.reset();
        Composing = false;
    }
}

void DesktopEvents::AppendText(input::EventPayload payload, const window::Metrics& metrics)
{
    input::Event sample{
        .Timestamp = std::chrono::steady_clock::now(),
        .DeviceId = kKeyboardDevice,
        .WindowId = metrics.Id,
        .Payload = std::move(payload),
    };
    Push(DesktopTextEvent{.Sample = std::move(sample), .Session = TextSession});
}

void DesktopEvents::ClearPreedit(const window::Metrics& actual)
{
    if (std::exchange(Composing, false))
    {
        AppendText(input::TextCompositionEvent(), actual);
        AppendText(input::TextSelectionEvent(), actual);
    }
}

void DesktopEvents::OnSample(const window::detail::TextSample& sample, const window::Metrics& metrics)
{
    using enum window::detail::TextAction;
    if (sample.Action == kBegin)
    {
        if (sample.Session > TextGeneration)
        {
            OnTextInputReset(metrics);
            TextGeneration = sample.Session;
            TextSession = std::make_shared<const TextInputSession>();
        }
        return;
    }
    if (!TextSession || sample.Session != TextGeneration)
    {
        return;
    }
    if (sample.Action == kMarked)
    {
        Composing = true;
        AppendText(input::TextCompositionEvent{.Text = sample.Text}, metrics);
        AppendText(input::TextSelectionEvent{.Anchor = sample.Anchor, .Caret = sample.Caret}, metrics);
        return;
    }
    ClearPreedit(metrics);
    if (sample.Action == kCommit && !sample.Text.empty())
    {
        AppendText(input::TextCommitEvent{.Text = sample.Text}, metrics);
    }
}
} // namespace pg::app::detail
