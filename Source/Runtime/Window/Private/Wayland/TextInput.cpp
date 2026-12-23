#include "TextInput.h"
#include "NativeView.h"
#include "WindowState.h"
#include "text-input-unstable-v3-client-protocol.h"
#include <PortableAssetPath.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <wayland-client-protocol.h>

namespace pg::window::detail
{
void TextInputBatch::Begin()
{
    Reset();
    FirstSerial = Serial + 1;
}

void TextInputBatch::Reset()
{
    FirstSerial.reset();
    Pending = {};
    Valid = true;
}

void TextInputBatch::Preedit(const char* text, std::int32_t anchor, std::int32_t caret)
{
    const std::string_view value = text != nullptr ? text : "";
    const auto boundary = [value](std::int32_t offset)
    {
        if (offset < 0 || std::cmp_greater(offset, value.size()))
        {
            return false;
        }
        const auto index = static_cast<std::size_t>(offset);
        return index == value.size() || !asset::detail::IsContinuationByte(static_cast<unsigned char>(value.at(index)));
    };
    if (!asset::detail::IsValidUtf8(value))
    {
        Valid = false;
        return;
    }
    if (!value.empty() && (anchor != -1 || caret != -1) && (!boundary(anchor) || !boundary(caret)))
    {
        // GNOME 46 转发 IBus libpinyin 预编辑时，可能用字节数和码点数同时表示文本末尾。
        if (!std::cmp_equal(anchor, value.size()) ||
            caret != std::ranges::count_if(value,
                                           [](unsigned char byte) { return !asset::detail::IsContinuationByte(byte); }))
        {
            Valid = false;
            return;
        }
        caret = anchor;
    }
    Pending.Preedit = value;
    Pending.Anchor = value.empty() || anchor < 0 ? 0U : static_cast<std::uint32_t>(anchor);
    Pending.Caret = value.empty() || caret < 0 ? 0U : static_cast<std::uint32_t>(caret);
}

void TextInputBatch::CommitText(const char* text)
{
    const std::string_view value = text != nullptr ? text : "";
    if (!asset::detail::IsValidUtf8(value))
    {
        Valid = false;
        return;
    }
    Pending.Commit = value;
}

std::optional<TextBatch> TextInputBatch::Done(std::uint32_t serial)
{
    auto pending = std::exchange(Pending, {});
    // 候选框移动可产生同一焦点内的多个 serial。仅丢弃启用前或尚未发出的 serial。
    const bool valid = std::exchange(Valid, true);
    if (!valid || !FirstSerial || serial - *FirstSerial > Serial - *FirstSerial)
    {
        return std::nullopt;
    }
    return pending;
}

namespace
{
void UpdateTextFocus(void* data, const wl_surface* surface, bool entered)
{
    auto& state = *static_cast<WindowState*>(data);
    if (state.Native.Surface.get() != surface)
    {
        return;
    }
    state.Text.Entered = entered;
    if (entered)
    {
        state.UpdateTextInput();
    }
    else
    {
        state.ResetTextInput();
    }
}

constexpr zwp_text_input_v3_listener kTextEvents{
    .enter = [](void* data, zwp_text_input_v3*, wl_surface* surface) { UpdateTextFocus(data, surface, true); },
    .leave = [](void* data, zwp_text_input_v3*, wl_surface* surface) { UpdateTextFocus(data, surface, false); },
    .preedit_string = [](void* data, zwp_text_input_v3*, const char* text, std::int32_t anchor, std::int32_t caret)
    { static_cast<WindowState*>(data)->Text.Batch.Preedit(text, anchor, caret); },
    .commit_string = [](void* data, zwp_text_input_v3*, const char* text)
    { static_cast<WindowState*>(data)->Text.Batch.CommitText(text); },
    // 没有向输入法发布周边文本，因而没有可供删除的已知范围。
    .delete_surrounding_text = [](void*, zwp_text_input_v3*, std::uint32_t, std::uint32_t) {},
    .done =
        [](void* data, zwp_text_input_v3*, std::uint32_t serial)
    {
        auto& state = *static_cast<WindowState*>(data);
        if (const auto batch = state.Text.Batch.Done(serial); batch && state.Events.SeatName)
        {
            state.Events.DispatchSeat({.Seat = *state.Events.SeatName, .Text = &*batch, .Actual = state.Events.Actual});
        }
    },
};
} // namespace

void WindowState::BindTextGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface)
{
    if (!Native.TextManager && interface == zwp_text_input_manager_v3_interface.name)
    {
        Native.TextManager = {static_cast<zwp_text_input_manager_v3*>(
                                  wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, 1)),
                              zwp_text_input_manager_v3_destroy};
    }
    if (Native.TextManager && Native.Seat && !Native.TextInput)
    {
        Native.TextInput = {zwp_text_input_manager_v3_get_text_input(Native.TextManager.get(), Native.Seat.get()),
                            zwp_text_input_v3_destroy};
        if (Native.TextInput && zwp_text_input_v3_add_listener(Native.TextInput.get(), &kTextEvents, this) < 0)
        {
            Native.TextInput.reset();
        }
    }
}

void WindowState::ResetTextInput()
{
    if (Text.Batch.Active())
    {
        if (Text.Entered && Native.TextInput)
        {
            zwp_text_input_v3_disable(Native.TextInput.get());
            zwp_text_input_v3_commit(Native.TextInput.get());
            Text.Batch.CommitState();
        }
        if (Events.NativeSink != nullptr)
        {
            Events.NativeSink->OnTextInputReset(Events.Actual);
        }
    }
    Text.Batch.Reset();
}

void WindowState::UpdateTextInput()
{
    if (!Text.Caret || !Text.Entered || !KeyboardEntered || Events.Actual.Minimized || !Native.TextInput)
    {
        ResetTextInput();
        return;
    }
    auto* input = Native.TextInput.get();
    if (!Text.Batch.Active())
    {
        Text.Batch.Begin();
        zwp_text_input_v3_enable(input);
    }
    const auto [x, y, height] = *Text.Caret;
    zwp_text_input_v3_set_cursor_rectangle(input, x, y, 1, height);
    zwp_text_input_v3_commit(input);
    Text.Batch.CommitState();
}
Status WindowState::ConfigureTextInput(bool enabled, Point caret, float lineHeight)
{
    if (!enabled)
    {
        Text.Caret.reset();
        ResetTextInput();
        return {};
    }
    const auto x = std::round(static_cast<double>(caret.X));
    const auto y = std::round(static_cast<double>(caret.Y));
    const auto height = std::ceil(static_cast<double>(lineHeight));
    const auto fits = [](double value)
    { return value >= std::numeric_limits<std::int32_t>::min() && value <= std::numeric_limits<std::int32_t>::max(); };
    if (!(lineHeight >= 0.F) || !fits(x) || !fits(x + 1) || !fits(y) || !fits(y + height) || !fits(height))
    {
        return Fail(Failure::kInvalidArgument);
    }
    const std::array rectangle{
        static_cast<std::int32_t>(x),
        static_cast<std::int32_t>(y),
        static_cast<std::int32_t>(height),
    };
    if (Text.Caret != rectangle)
    {
        Text.Caret = rectangle;
        UpdateTextInput();
    }
    return Native.TextInput ? Status{} : Fail(Failure::kTextInputUnavailable);
}
} // namespace pg::window::detail

namespace pg::window
{
Status Window::SetTextInput(bool enabled, Point caret, float lineHeight)
{
    if (auto ready = State->CheckIdle(); !ready)
    {
        return ready;
    }
    if (!State->Native.Surface)
    {
        return detail::Fail(detail::Failure::kClosed);
    }
    return State->ConfigureTextInput(enabled, caret, lineHeight);
}
} // namespace pg::window
