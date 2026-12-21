#pragma once

#include "GamepadSource.h"
#include "NativeView.h"
#include <InputEvent.h>
#include <bitset>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace pg::app::detail
{
// 命令确认随 WindowEvent 按原序入队，宿主在 WndProc 返回后分派给控制器。
using DesktopEvent = std::variant<window::WindowEvent, input::Event>;

class DesktopEvents final : public window::detail::NativeEventSink
{
public:
    [[nodiscard]] Status OnWindow(const window::WindowEvent& event) override;
    [[nodiscard]] Status OnMessage(const window::detail::NativeMessage& message) override;
    void OnTextInputReset(const window::Metrics& actual) override;
    void ClearPreedit(const window::Metrics& actual);
    void Push(DesktopEvent event);
    [[nodiscard]] std::vector<DesktopEvent> Drain();
    [[nodiscard]] Status PollGamepads(GamepadSource& source) { return Pads.Poll(source, *this); }

    struct KeyboardState
    {
        std::bitset<512> ImeKeys;
        std::wstring Preedit;
        std::vector<BYTE> Attributes;
        std::size_t Cursor{};
        struct SurrogateRun
        {
            wchar_t Unit{};
            std::uint16_t Count{};
        };
        SurrogateRun PendingHigh;
        bool Composing{};
    };
    [[nodiscard]] KeyboardState& Keyboard() noexcept { return State; }

private:
    GamepadPump Pads;
    std::vector<DesktopEvent> Pending;
    KeyboardState State;
};
} // namespace pg::app::detail
