#include "EditorRouter.h"
#include "AssetBrowser.h"
#include "DesktopEvents.h"
#include "EditorInput.h"
#include "EditorPlatform.h"
#include "EditorPlay.h"
#include "PlayInput.h"
#include <InputContext.h>
#include <InputEvent.h>
#include <Result.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <Window.h>
#include <algorithm>
#include <expected>
#include <imgui.h>
#include <optional>
#include <variant>
namespace pg::editor
{
InputFocus EditorRouter::Focus() const noexcept
{
    return Play.Context() != 0 && Desktop.FocusedContext() == Play.Context() ? InputFocus::kGame : InputFocus::kEditor;
}
pg::Status EditorRouter::StartPlay(ScenePlaySession& session, scene::SceneReport& report,
                                   EditorPlay::Clock::time_point now)
{
    auto status = Play.Start(session, report, now);
    if (status)
    {
        Platform.LeaveEditor();
    }
    return status;
}
void EditorRouter::ChangeFocus(InputFocus focus)
{
    if (Focus() == focus)
    {
        return;
    }
    if (focus == InputFocus::kGame)
    {
        Platform.LeaveEditor();
    }
    else if (auto* controller = Desktop.Controller())
    {
        Transition = controller->RevokePointer();
        if (!Transition)
        {
            return;
        }
    }
    Transition = Desktop.Focus(focus == InputFocus::kGame ? std::optional{Play.Context()} : Desktop.EditorContext());
}
InputRoute EditorRouter::Route(const input::Event& event, UiHit hit)
{
    using enum InputRoute;
    Transition = {};
    if (event.WindowId && event.WindowId != Desktop.SurfaceId())
    {
        return kFocusOnly;
    }
    const auto* button = std::get_if<input::MouseButtonEvent>(&event.Payload);
    const auto* key = std::get_if<input::KeyEvent>(&event.Payload);
    const auto* pad = std::get_if<input::GamepadButtonEvent>(&event.Payload);
    const bool mouse = button != nullptr || std::holds_alternative<input::MousePositionEvent>(event.Payload) ||
                       std::holds_alternative<input::MouseMotionEvent>(event.Payload) ||
                       std::holds_alternative<input::MouseWheelEvent>(event.Payload);
    if (mouse && event.SynthesizedFromTouch)
    {
        return kFocusOnly;
    }
    if (std::holds_alternative<input::DeviceDisconnectedEvent>(event.Payload))
    {
        std::erase_if(Held, [&](const auto& entry) { return entry.first.first == event.DeviceId; });
    }
    if (!Desktop.FocusedContext())
    {
        return kFocusOnly;
    }
    auto route = Focus() == InputFocus::kGame ? kGame : kEditor;
    Source source{event.DeviceId, Control{}};
    bool down{};
    if (button != nullptr)
    {
        source.second = button->Button;
        down = button->Down;
    }
    else if (key != nullptr)
    {
        source.second = key->Physical;
        down = key->Down;
    }
    else if (pad != nullptr)
    {
        source.second = pad->Button;
        down = pad->Down;
    }
    else
    {
        return route;
    }
    if (const auto found = Held.find(source); found != Held.end())
    {
        const auto owner = found->second;
        if (!down)
        {
            Held.erase(found);
        }
        return owner == route ? owner : kFocusOnly;
    }
    if (!down || (key != nullptr && key->Repeat))
    {
        return kFocusOnly;
    }
    if (key != nullptr && key->Physical == input::PhysicalKey::kEscape && !key->ConsumedByIme && route == kGame)
    {
        ChangeFocus(InputFocus::kEditor);
        route = kFocusOnly;
    }
    else if (button != nullptr)
    {
        // 鼠标释放和下一次 ImGui 帧之间仍可能有待交付的资产，期间不能把焦点交给 PIE。
        const auto* payload = ImGui::GetCurrentContext() != nullptr ? ImGui::GetDragDropPayload() : nullptr;
        const bool dragging =
            (payload != nullptr && payload->IsDataType(kAssetPayload)) ||
            std::ranges::any_of(
                Held, [](const auto& entry)
                { return entry.second == kEditor && std::holds_alternative<input::MouseButton>(entry.first.second); });
        if (hit == UiHit::kEditor && route == kGame)
        {
            ChangeFocus(InputFocus::kEditor);
            route = kEditor;
        }
        else if (hit == UiHit::kScene && !dragging && route == kEditor && Desktop.CanAdvance() &&
                 Play.Play().Mode() == EditorPlay::State::kPlaying && !Play.Play().ConfirmingClose())
        {
            ChangeFocus(InputFocus::kGame);
            route = kFocusOnly;
        }
    }
    if (!Transition)
    {
        route = kFocusOnly;
    }
    Held.emplace(source, route);
    return route;
}
pg::Status EditorRouter::Dispatch(const app::detail::DesktopEvent& event, UiHit hit)
{
    const auto editor = Desktop.EditorContext();
    if (const auto* message = std::get_if<window::WindowEvent>(&event))
    {
        using enum window::EventKind;
        if (message->NativeGeneration != 0 && message->NativeGeneration != Desktop.SurfaceId())
        {
            return {};
        }
        if (message->Kind == kFocusLost || message->Kind == kSurfaceInvalidated || message->Kind == kMinimized)
        {
            Held.clear();
            Platform.SetFocus(false);
        }
        else if (message->Kind == kFocusGained || message->Kind == kRestored)
        {
            Platform.SetFocus(true);
        }
        else if (message->Kind == kCaptureLost)
        {
            Platform.ClearDrag();
            std::erase_if(Held, [](const auto& entry)
                          { return std::holds_alternative<input::MouseButton>(entry.first.second); });
        }
        return Desktop.Dispatch(event, editor);
    }
    const auto* text = std::get_if<app::detail::DesktopTextEvent>(&event);
    if (text != nullptr && (text->Session.expired() || Focus() != InputFocus::kEditor))
    {
        return {};
    }
    const auto& sample = text != nullptr ? text->Sample : std::get<input::Event>(event);
    const auto route = Route(sample, hit);
    std::optional<input::ContextId> receiver;
    if (route == InputRoute::kEditor)
    {
        receiver = editor;
    }
    else if (route == InputRoute::kGame)
    {
        receiver = Play.Context();
    }
    if (auto status = Desktop.Dispatch(event, receiver); !status)
    {
        return status;
    }
    if (!Transition)
    {
        return Transition;
    }
    if ((!sample.WindowId || sample.WindowId == Desktop.SurfaceId()) &&
        std::holds_alternative<input::DeviceDisconnectedEvent>(sample.Payload))
    {
        Platform.Disconnect(sample.DeviceId);
    }
    if (route == InputRoute::kGame && std::holds_alternative<input::MousePositionEvent>(sample.Payload))
    {
        Platform.Feed(sample);
    }
    if (!editor || route != InputRoute::kEditor)
    {
        return {};
    }
    auto step = Desktop.System().BeginStep(*editor);
    if (!step)
    {
        return std::unexpected(step.error());
    }
    for (const auto& raw : step->RawEvents())
    {
        if (text != nullptr)
        {
            Platform.FeedText(raw, text->Session);
        }
        else
        {
            Platform.Feed(raw);
        }
    }
    return Desktop.System().EndStep(*editor);
}
} // namespace pg::editor
