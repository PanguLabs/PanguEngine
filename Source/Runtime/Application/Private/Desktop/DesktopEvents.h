#pragma once

#include "GamepadSource.h"
#include "NativeView.h"
#ifdef __linux__
#include "WaylandKeyboardState.h"
#else
#include "PlatformKeyboardState.h"
#endif
#include <InputEvent.h>
#include <PanguPlatform.h>
#include <Result.h>
#include <Window.h>
#if PG_PLATFORM_MACOS
#include <bitset>
#include <cstdint>
#endif
#ifdef __linux__
#include <cstddef>
#endif
#include <memory>
#include <optional>
#include <variant>
#include <vector>

namespace pg::app::detail
{
// 窗口命令确认与输入事件共用队列，宿主在原生回调返回后按接收顺序分派。
struct TextInputSession
{
};

struct DesktopTextEvent
{
    input::Event Sample;
    std::weak_ptr<const TextInputSession> Session;
};

using DesktopEvent = std::variant<window::WindowEvent, input::Event, DesktopTextEvent>;

class DesktopEvents final : public window::detail::NativeEventSink
{
public:
    [[nodiscard]] Status OnWindow(const window::WindowEvent& event) override;
    [[nodiscard]] Status OnMessage(const window::detail::NativeMessage& message) override;
    void OnTextInputReset(const window::Metrics& actual) override;
    void ClearPreedit(const window::Metrics& actual);
#ifdef __linux__
    [[nodiscard]] std::optional<window::detail::KeyboardClock::time_point> NextKeyboardRepeat() const noexcept override
    {
        return State.RepeatAt;
    }
    void OnPointer(const window::detail::PointerSample& pointer, const window::Metrics& metrics);
    void OnText(const window::detail::TextBatch& batch, const window::Metrics& metrics);
#endif
    void Push(DesktopEvent event);
    [[nodiscard]] std::vector<DesktopEvent> Drain();
    [[nodiscard]] Status PollGamepads(GamepadSource& source) { return Pads.Poll(source, *this); }

    [[nodiscard]] PlatformKeyboardState& Keyboard() noexcept { return State; }

private:
    GamepadPump Pads;
    std::vector<DesktopEvent> Pending;
#ifdef __linux__
    std::optional<std::size_t> PendingScroll;
#endif
#if defined(__linux__) || PG_PLATFORM_MACOS
    std::shared_ptr<const TextInputSession> TextSession;
    void AppendText(input::EventPayload payload, const window::Metrics& metrics);
#endif
#if PG_PLATFORM_MACOS
    void OnSample(const window::detail::KeySample& sample, const window::Metrics& metrics);
    void OnSample(const window::detail::PointerMotion& motion, const window::Metrics& metrics);
    void OnSample(const window::detail::PointerButton& button, const window::Metrics& metrics);
    void OnSample(const window::detail::PointerScroll& scroll, const window::Metrics& metrics);
    void OnSample(const window::detail::TextSample& sample, const window::Metrics& metrics);
    std::bitset<5> MouseButtons;
    std::bitset<256> ImeKeys;
    std::uint64_t InputGeneration{};
    std::uint64_t TextGeneration{};
    bool InputFocused{};
    bool Composing{};
#endif
    PlatformKeyboardState State;
};
} // namespace pg::app::detail
