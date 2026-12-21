#pragma once

#include "DesktopEvents.h"
#include <span>

namespace pg::app::detail
{
using window::detail::NativeMessage;
inline constexpr input::DeviceId kKeyboardDevice = 1;
inline constexpr input::DeviceId kMouseDevice = 2;
void AppendInput(input::DeviceId device, const window::Metrics& metrics, input::EventPayload payload,
                 DesktopEvents& events);
[[nodiscard]] Status TranslateMessageInput(const NativeMessage& message, const window::Metrics& metrics,
                                           DesktopEvents& events);
void AppendKey(const NativeMessage& message, const window::Metrics& metrics, input::LogicalKey logical,
               DesktopEvents& events);
void AppendRawMouse(const RAWMOUSE& mouse, const window::Metrics& metrics, DesktopEvents& events);
[[nodiscard]] Status TranslatePointer(const NativeMessage& message, const window::Metrics& metrics,
                                      DesktopEvents& events);
[[nodiscard]] Status TranslateText(const NativeMessage& message, const window::Metrics& metrics, DesktopEvents& events);
struct CompositionUpdate
{
    std::optional<std::wstring_view> Result = std::nullopt;
    std::optional<std::wstring_view> Preedit = std::nullopt;
    std::optional<std::size_t> Cursor = std::nullopt;
    std::optional<std::span<const BYTE>> Attributes = std::nullopt;
};
[[nodiscard]] Status ApplyComposition(const CompositionUpdate& update, const window::Metrics& metrics,
                                      DesktopEvents& events);
[[nodiscard]] inline std::unexpected<Error> InputError(DWORD native)
{
    return std::unexpected(Error(ErrorDomainId::Constant<0x70672e77696e696eULL>(), 1,
                                 {.Source = NativeErrorSourceId{0x77696e3332ULL}, .Value = native}));
}
} // namespace pg::app::detail
