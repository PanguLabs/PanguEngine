#pragma once
#include "DesktopEvents.h"
#include "WindowController.h"
#include <InputSystem.h>
#include <optional>

namespace pg::app::detail
{
class GameInput;
enum class PauseReason : std::uint8_t
{
    kMinimized,
    kCloseConfirmation,
};

class DesktopInput final
{
public:
    [[nodiscard]] input::InputSystem& System() noexcept { return Inputs; }
    [[nodiscard]] auto FocusedContext() const noexcept { return Focused; }
    [[nodiscard]] auto EditorContext() const noexcept { return Editor; }
    [[nodiscard]] auto SurfaceId() const noexcept { return Surface; }
    // 窗口创建后即登记标识，首次 Play 前也按窗口过滤。
    [[nodiscard]] Result<input::ContextId> OpenEditor(input::WindowId surface);
    [[nodiscard]] Status EndEditorFrame();
    // 在 Start 成功后绑定，BeginStop 自动解绑。驱动和本对象须活过绑定期。
    [[nodiscard]] Status Attach(GameInput& game, WindowDriver& driver);
    [[nodiscard]] WindowController* Controller() noexcept { return Controls ? &*Controls : nullptr; }
    [[nodiscard]] Status Dispatch(const DesktopEvent& event, std::optional<input::ContextId> receiver);
    [[nodiscard]] Status Focus(std::optional<input::ContextId> owner);
    [[nodiscard]] Status Suspend(PauseReason reason, bool value);
    [[nodiscard]] bool CanAdvance() const noexcept { return !Minimized && !Confirming; }
    [[nodiscard]] bool TakeClockReset() noexcept;

private:
    [[nodiscard]] Status Detach();
    [[nodiscard]] Status UpdateFocus();
    input::InputSystem Inputs;
    std::optional<input::ContextId> Editor;
    std::optional<input::ContextId> Focused;
    GameInput* Game{};
    std::optional<WindowController> Controls;
    std::optional<input::WindowId> Surface;
    bool Minimized{};
    bool Confirming{};
    bool ResetClock{};
};
} // namespace pg::app::detail
