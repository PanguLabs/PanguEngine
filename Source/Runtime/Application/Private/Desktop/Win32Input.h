#pragma once

#include "DesktopDevice.h" // IWYU pragma: export
#include "DesktopEvents.h"
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

namespace pg::app::detail
{
using window::detail::NativeMessage;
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
    std::optional<std::span<const std::uint8_t>> Attributes = std::nullopt;
};
[[nodiscard]] Status ApplyComposition(const CompositionUpdate& update, const window::Metrics& metrics,
                                      DesktopEvents& events);
[[nodiscard]] inline std::unexpected<Error> InputError(DWORD native)
{
    return std::unexpected(Error(ErrorDomainId::Constant<0x70672e77696e696eULL>(), 1,
                                 {.Source = NativeErrorSourceId{0x77696e3332ULL}, .Value = native}));
}
} // namespace pg::app::detail
