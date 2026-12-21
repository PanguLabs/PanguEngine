#pragma once
#include "DesktopInput.h"
#include "EditorInput.h"
#include "EditorPlay.h"
#include <map>
#include <variant>
namespace pg::editor
{
class PlayInput;
class EditorPlatform;
class EditorRouter final
{
public:
    EditorRouter(app::detail::DesktopInput& desktop, EditorPlatform& platform, PlayInput& play)
        : Desktop(desktop)
        , Platform(platform)
        , Play(play)
    {
    }
    EditorRouter(const EditorRouter&) = delete;
    EditorRouter& operator=(const EditorRouter&) = delete;
    EditorRouter(EditorRouter&&) = delete;
    EditorRouter& operator=(EditorRouter&&) = delete;
    ~EditorRouter() = default;
    [[nodiscard]] InputRoute Route(const input::Event& event, UiHit hit);
    [[nodiscard]] InputFocus Focus() const noexcept;
    [[nodiscard]] pg::Status Dispatch(const app::detail::DesktopEvent& event, UiHit hit);
    [[nodiscard]] pg::Status StartPlay(ScenePlaySession& session, scene::SceneReport& report,
                                       EditorPlay::Clock::time_point now);

private:
    using Control = std::variant<input::MouseButton, input::PhysicalKey, input::GamepadButton>;
    using Source = std::pair<input::DeviceId, Control>;
    void ChangeFocus(InputFocus focus);
    app::detail::DesktopInput& Desktop;
    EditorPlatform& Platform;
    PlayInput& Play;
    std::map<Source, InputRoute> Held;
    pg::Status Transition;
};
} // namespace pg::editor
