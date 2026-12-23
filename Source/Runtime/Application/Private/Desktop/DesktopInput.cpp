#include "DesktopInput.h"
#include "DesktopEvents.h"
#include "GameInput.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "Result.h"
#include "Window.h"
#include "WindowController.h"
#include "WindowTypes.h"
#include <ModuleError.h>
#include <expected>
#include <optional>
#include <utility>
#include <variant>

namespace pg::app::detail
{
Result<input::ContextId> DesktopInput::OpenEditor(input::WindowId surface)
{
    if (surface == 0 || (Surface && *Surface != surface))
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    if (Editor)
    {
        return *Editor;
    }
    auto id = Inputs.CreateContext({}, {});
    if (id)
    {
        Surface = surface;
        Editor = *id;
    }
    return id;
}
Status DesktopInput::EndEditorFrame()
{
    if (!Editor)
    {
        return {};
    }
    if (const auto step = Inputs.BeginStep(*Editor); !step)
    {
        return std::unexpected(step.error());
    }
    return Inputs.EndStep(*Editor);
}

Status DesktopInput::Attach(GameInput& game, WindowDriver& driver)
{
    const auto actual = driver.Current();
    if (Game != nullptr || game.System != &Inputs || game.Detach || actual.Id == 0 ||
        (Surface && *Surface != actual.Id))
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    if (auto result = Inputs.SetSuspended(game.Context(), !CanAdvance()); !result)
    {
        return result;
    }
    Game = &game;
    Controls.emplace(game.Queue(), driver);
    game.Detach = [this] { return Detach(); };
    Surface = actual.Id;
    const auto supported = driver.Supported();
    auto policy = game.Queue().CurrentPolicy();
    policy.SurfaceGeneration = actual.Id;
    policy.Windowed = actual.Display == window::Mode::kWindowed;
    policy.SupportsCapture = supported.Capture;
    policy.SupportsRelativeMouse = supported.Relative;
    policy.SupportsMode = supported.Display;
    policy.SupportsSize = supported.Size;
    policy.SupportsTitle = supported.Title;
    game.Queue().Update(policy);
    return UpdateFocus();
}

Status DesktopInput::Detach()
{
    auto released = Controller()->RevokePointer();
    const bool ownedFocus = Focused == Game->Context();
    Controls.reset();
    Game = nullptr;
    if (ownedFocus)
    {
        const auto cleared = Focus({});
        if (!cleared)
        {
            released = cleared;
        }
    }
    return released;
}
Status DesktopInput::UpdateFocus()
{
    if (Game == nullptr)
    {
        return {};
    }
    auto policy = Game->Queue().CurrentPolicy();
    const bool focused = CanAdvance() && Focused == Game->Context();
    if (policy.Focused == focused)
    {
        return {};
    }
    ++policy.FocusGeneration;
    policy.Focused = focused;
    Game->Queue().Update(policy);
    return focused ? Status{} : Controller()->RevokePointer();
}
Status DesktopInput::Focus(std::optional<input::ContextId> owner)
{
    if (owner && owner != Editor && (Game == nullptr || *owner != Game->Context()))
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    if (auto status = Inputs.SetFocus(owner); !status)
    {
        return status;
    }
    Focused = owner;
    return UpdateFocus();
}
Status DesktopInput::Suspend(PauseReason reason, bool value)
{
    const bool advancing = CanAdvance();
    (reason == PauseReason::kMinimized ? Minimized : Confirming) = value;
    if (advancing == CanAdvance())
    {
        return {};
    }
    if (Game != nullptr)
    {
        if (auto status = Inputs.SetSuspended(Game->Context(), !CanAdvance()); !status)
        {
            return status;
        }
    }
    ResetClock = CanAdvance();
    return UpdateFocus();
}
bool DesktopInput::TakeClockReset() noexcept { return std::exchange(ResetClock, false); }

Status DesktopInput::Dispatch(const DesktopEvent& event, std::optional<input::ContextId> receiver)
{
    const auto* text = std::get_if<DesktopTextEvent>(&event);
    if (text != nullptr && (text->Session.expired() || !Editor || receiver != Editor))
    {
        return {};
    }
    if (const auto* sample = text == nullptr ? std::get_if<input::Event>(&event) : &text->Sample)
    {
        // 手柄无窗口编号。错窗样本仍须推进共享设备状态和接收序号。
        if (receiver != Focused || (sample->WindowId && Surface && sample->WindowId != Surface))
        {
            receiver.reset();
        }
        return Inputs.Submit(*sample, receiver);
    }
    const auto& message = std::get<window::WindowEvent>(event);
    using enum window::EventKind;
    if (message.NativeGeneration != 0 && Surface && message.NativeGeneration != *Surface)
    {
        return {};
    }
    if (message.Kind == kConfirmation)
    {
        return Controls && message.Ack ? Controls->OnConfirmation(*message.Ack) : Status{};
    }
    if (message.Kind == kSurfaceInvalidated)
    {
        Surface = 0;
    }
    if (Game != nullptr)
    {
        auto policy = Game->Queue().CurrentPolicy();
        policy.Windowed = message.Actual.Display == window::Mode::kWindowed;
        if (message.Kind == kSurfaceInvalidated)
        {
            policy.SurfaceGeneration = 0;
        }
        Game->Queue().Update(policy);
    }
    switch (message.Kind)
    {
    case kFocusGained:
        return Focus(receiver);
    case kFocusLost:
    case kSurfaceInvalidated:
        if (auto status = Inputs.LoseWindowFocus(); !status)
        {
            return status;
        }
        Focused.reset();
        return UpdateFocus();
    case kMinimized:
        return Suspend(PauseReason::kMinimized, true);
    case kRestored:
        return Suspend(PauseReason::kMinimized, false);
    case kCaptureLost:
        if (Focused)
        {
            if (auto status = Inputs.LoseCapture(*Focused); !status)
            {
                return status;
            }
        }
        return Controls ? Controls->RevokePointer() : Status{};
    default:
        return {};
    }
}
} // namespace pg::app::detail
