#include "DesktopEvents.h"
#include "InputEvent.h"
#include "Result.h"
#include "Win32Input.h"
#include "Window.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <errhandlingapi.h>
#include <expected>
#include <imm.h>
#include <limits>
#include <minwindef.h>
#include <string>
#include <string_view>
#include <stringapiset.h>
#include <utility>
#include <vector>
#include <winerror.h>
#include <winnls.h>
#include <winnt.h>
#include <winuser.h>

namespace pg::app::detail
{
namespace
{
[[nodiscard]] Result<std::string> Utf8(std::wstring_view wide)
{
    if (wide.empty())
    {
        return std::string{};
    }
    if (wide.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
    {
        return InputError(ERROR_ARITHMETIC_OVERFLOW);
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (bytes == 0)
    {
        return InputError(GetLastError());
    }
    std::string result(static_cast<size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()), result.data(),
                            bytes, nullptr, nullptr) == 0)
    {
        return InputError(GetLastError());
    }
    return result;
}

[[nodiscard]] Result<std::uint32_t> ByteOffset(std::wstring_view text, size_t index)
{
    index = std::min(index, text.size());
    if (index != 0 && index < text.size() && IS_LOW_SURROGATE(text.at(index)))
    {
        --index;
    }
    return Utf8(text.substr(0, index))
        .transform([](const std::string& utf8) { return static_cast<std::uint32_t>(utf8.size()); });
}

template <typename Buffer>
[[nodiscard]] Status ReadField(HIMC context, DWORD field, Buffer& buffer)
{
    const LONG size = ImmGetCompositionStringW(context, field, nullptr, 0);
    if (size < 0 || static_cast<size_t>(size) % sizeof(typename Buffer::value_type) != 0)
    {
        return InputError(ERROR_INVALID_DATA);
    }
    buffer.resize(static_cast<size_t>(size) / sizeof(typename Buffer::value_type));
    if (size > 0 && ImmGetCompositionStringW(context, field, buffer.data(), static_cast<DWORD>(size)) != size)
    {
        return InputError(ERROR_INVALID_DATA);
    }
    return {};
}

[[nodiscard]] Status ReadComposition(HIMC context, DWORD flags, const window::Metrics& metrics, DesktopEvents& events)
{
    std::wstring result;
    std::wstring preedit;
    std::vector<std::uint8_t> attributes;
    CompositionUpdate update;
    if ((flags & GCS_RESULTSTR) != 0)
    {
        if (auto read = ReadField(context, GCS_RESULTSTR, result); !read)
        {
            return read;
        }
        update.Result = result;
    }
    if ((flags & GCS_COMPSTR) != 0)
    {
        if (auto read = ReadField(context, GCS_COMPSTR, preedit); !read)
        {
            return read;
        }
        update.Preedit = preedit;
    }
    if ((flags & GCS_COMPATTR) != 0)
    {
        if (auto read = ReadField(context, GCS_COMPATTR, attributes); !read)
        {
            return read;
        }
        update.Attributes = attributes;
    }
    if ((flags & GCS_CURSORPOS) != 0)
    {
        const LONG cursor = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
        if (cursor < 0)
        {
            return InputError(ERROR_INVALID_DATA);
        }
        update.Cursor = static_cast<size_t>(cursor);
    }
    return ApplyComposition(update, metrics, events);
}

[[nodiscard]] Status Character(wchar_t unit, std::uint16_t repeat, const window::Metrics& metrics,
                               DesktopEvents& events)
{
    auto& state = events.Keyboard();
    const auto high = std::exchange(state.PendingHigh, {});
    if (state.Composing || unit < L' ' || unit == 0x7f)
    {
        return {};
    }
    if (IS_HIGH_SURROGATE(unit))
    {
        state.PendingHigh = {.Unit = unit, .Count = repeat};
        return {};
    }
    const std::array units{high.Unit, unit};
    if (IS_LOW_SURROGATE(unit))
    {
        repeat = std::min(high.Count, repeat);
        if (repeat == 0)
        {
            return {};
        }
        if (high.Count > repeat)
        {
            state.PendingHigh = {.Unit = high.Unit, .Count = static_cast<std::uint16_t>(high.Count - repeat)};
        }
    }
    auto converted = Utf8(IS_LOW_SURROGATE(unit) ? std::wstring_view(units.data(), 2) : std::wstring_view(&unit, 1));
    if (!converted)
    {
        return std::unexpected(converted.error());
    }
    if (repeat > 1)
    {
        // 重复完整 Unicode 字符，避免把 UTF-16 高低代理分别复制成无效序列。
        const std::string scalar = *converted;
        converted->reserve(scalar.size() * repeat);
        for (std::uint16_t i = 1; i < repeat; ++i)
        {
            converted->append(scalar);
        }
    }
    AppendInput(kKeyboardDevice, metrics, input::TextCommitEvent{.Text = std::move(*converted)}, events);
    return {};
}
} // namespace

void DesktopEvents::OnTextInputReset(const window::Metrics& actual)
{
    State.Composing = false;
    ClearPreedit(actual);
}

void DesktopEvents::ClearPreedit(const window::Metrics& actual)
{
    if (!State.Preedit.empty())
    {
        const input::TextCompositionEvent clearedText;
        const input::TextSelectionEvent clearedSelection;
        AppendInput(kKeyboardDevice, actual, clearedText, *this);
        AppendInput(kKeyboardDevice, actual, clearedSelection, *this);
    }
    State.PendingHigh = {};
    State.Preedit.clear();
    State.Attributes.clear();
    State.Cursor = 0;
}

Status ApplyComposition(const CompositionUpdate& update, const window::Metrics& metrics, DesktopEvents& events)
{
    auto& state = events.Keyboard();
    if (update.Result)
    {
        auto result = Utf8(*update.Result);
        if (!result)
        {
            return std::unexpected(result.error());
        }
        if (!result->empty())
        {
            AppendInput(kKeyboardDevice, metrics, input::TextCommitEvent{.Text = std::move(*result)}, events);
        }
        // 结果可先于 WM_IME_ENDCOMPOSITION，期间按键仍由输入法持有。
        events.ClearPreedit(metrics);
    }
    if (!update.Preedit && !update.Cursor && !update.Attributes)
    {
        return {};
    }
    if (update.Preedit)
    {
        auto text = Utf8(*update.Preedit);
        if (!text)
        {
            return std::unexpected(text.error());
        }
        state.Preedit = *update.Preedit;
        state.Attributes.clear();
        AppendInput(kKeyboardDevice, metrics, input::TextCompositionEvent{.Text = std::move(*text)}, events);
    }
    state.Composing = true;
    state.Cursor = std::min(update.Cursor.value_or(state.Cursor), state.Preedit.size());
    if (update.Attributes)
    {
        state.Attributes.assign(update.Attributes->begin(), update.Attributes->end());
    }
    // IMM32 的目标段按 UTF-16 单元标注，保留插入点所在端的选择方向。
    const auto target = [](std::uint8_t value)
    { return value == ATTR_TARGET_CONVERTED || value == ATTR_TARGET_NOTCONVERTED; };
    const auto first = std::ranges::find_if(state.Attributes, target);
    const auto last = std::find_if_not(first, state.Attributes.end(), target);
    auto anchorIndex = state.Cursor;
    if (first != last)
    {
        const auto start = static_cast<size_t>(first - state.Attributes.begin());
        anchorIndex = state.Cursor <= start ? static_cast<size_t>(last - state.Attributes.begin()) : start;
    }
    auto anchor = ByteOffset(state.Preedit, anchorIndex);
    auto caret = ByteOffset(state.Preedit, state.Cursor);
    if (!anchor || !caret)
    {
        return InputError(ERROR_NO_UNICODE_TRANSLATION);
    }
    AppendInput(kKeyboardDevice, metrics, input::TextSelectionEvent{.Anchor = *anchor, .Caret = *caret}, events);
    return {};
}

Status TranslateText(const NativeMessage& message, const window::Metrics& metrics, DesktopEvents& events)
{
    auto& state = events.Keyboard();
    if (message.Id == WM_KILLFOCUS || message.Id == WM_DESTROY)
    {
        events.OnTextInputReset(metrics);
        state.ImeKeys.reset();
        return {};
    }
    if (!message.TextEnabled)
    {
        return {};
    }
    switch (message.Id)
    {
    case WM_IME_STARTCOMPOSITION:
        events.OnTextInputReset(metrics);
        state.Composing = true;
        break;
    case WM_IME_ENDCOMPOSITION:
        events.OnTextInputReset(metrics);
        break;
    case WM_IME_COMPOSITION:
    {
        if (message.LParam == 0)
        {
            events.OnTextInputReset(metrics);
            return {};
        }
        auto* context = ImmGetContext(message.Handle);
        if (context == nullptr)
        {
            return InputError(ERROR_NOT_SUPPORTED);
        }
        auto result = ReadComposition(context, static_cast<DWORD>(message.LParam), metrics, events);
        ImmReleaseContext(message.Handle, context);
        return result;
    }
    case WM_CHAR:
        return Character(static_cast<wchar_t>(message.WParam), std::max<std::uint16_t>(1, LOWORD(message.LParam)),
                         metrics, events);
    default:
        break;
    }
    return {};
}
} // namespace pg::app::detail
