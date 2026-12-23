#include "NativeView.h"
#include "WindowState.h"

#include <Window.h>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <wayland-client-protocol.h>
#include <wayland-util.h>

namespace pg::window::detail
{
namespace
{
class KeymapFd final
{
public:
    explicit KeymapFd(int fd) noexcept
        : Fd(fd)
    {
    }
    ~KeymapFd()
    {
        if (Fd >= 0)
        {
            close(Fd);
        }
    }
    KeymapFd(const KeymapFd&) = delete;
    KeymapFd& operator=(const KeymapFd&) = delete;
    KeymapFd(KeymapFd&&) = delete;
    KeymapFd& operator=(KeymapFd&&) = delete;

private:
    int Fd;
};

[[nodiscard]] WindowState* CurrentKeyboard(void* data, const wl_keyboard* keyboard)
{
    auto& state = *static_cast<WindowState*>(data);
    return state.Native.Keyboard.get() == keyboard ? &state : nullptr;
}

// wl_keyboard_listener 的 C 回调签名使用可变指针。
// NOLINTBEGIN(misc-const-correctness)
void OnKeymap(void* data, wl_keyboard* keyboard, std::uint32_t format, int fd, std::uint32_t size)
{
    const auto text = ReadKeyboardKeymap(format, fd, size);
    if (auto* state = CurrentKeyboard(data, keyboard); state != nullptr && !text.empty())
    {
        state->DispatchKeyboard(KeyboardKeymap{text});
    }
}

void OnEnter(void* data, wl_keyboard* keyboard, std::uint32_t /*serial*/, wl_surface* surface, wl_array* keys)
{
    auto* state = CurrentKeyboard(data, keyboard);
    if (state == nullptr || state->KeyboardEntered || state->Native.Surface.get() != surface)
    {
        return;
    }
    if (keys->size % sizeof(std::uint32_t) != 0)
    {
        state->Events.Record(Fail(Failure::kDispatch));
        return;
    }
    state->DispatchKeyboard(
        KeyboardEnter{std::span{static_cast<const std::uint32_t*>(keys->data), keys->size / sizeof(std::uint32_t)}});
    state->SetKeyboardEntered(true);
}

void OnLeave(void* data, wl_keyboard* keyboard, std::uint32_t /*serial*/, wl_surface* surface)
{
    if (auto* state = CurrentKeyboard(data, keyboard); state != nullptr && state->Native.Surface.get() == surface)
    {
        state->SetKeyboardEntered(false);
    }
}

void OnKey(void* data, wl_keyboard* keyboard, std::uint32_t serial, std::uint32_t /*time*/, std::uint32_t key,
           std::uint32_t value)
{
    if (auto* state = CurrentKeyboard(data, keyboard);
        state != nullptr && state->KeyboardEntered &&
        (value == WL_KEYBOARD_KEY_STATE_PRESSED || value == WL_KEYBOARD_KEY_STATE_RELEASED))
    {
        state->Clipboard.Serial = serial;
        state->DispatchKeyboard(KeyboardKey{.Code = key, .Down = value == WL_KEYBOARD_KEY_STATE_PRESSED});
    }
}

void OnModifiers(void* data, wl_keyboard* keyboard, std::uint32_t /*serial*/, std::uint32_t depressed,
                 std::uint32_t latched, std::uint32_t locked, std::uint32_t group)
{
    if (auto* state = CurrentKeyboard(data, keyboard))
    {
        state->DispatchKeyboard(
            KeyboardModifiers{.Depressed = depressed, .Latched = latched, .Locked = locked, .Group = group});
    }
}

void OnRepeat(void* data, wl_keyboard* keyboard, std::int32_t rate, std::int32_t delay)
{
    if (auto* state = CurrentKeyboard(data, keyboard))
    {
        state->DispatchKeyboard(KeyboardRepeat{.Rate = rate, .Delay = delay});
    }
}

// NOLINTEND(misc-const-correctness)
constexpr wl_keyboard_listener kKeyboardEvents{
    .keymap = OnKeymap,
    .enter = OnEnter,
    .leave = OnLeave,
    .key = OnKey,
    .modifiers = OnModifiers,
    .repeat_info = OnRepeat,
};
} // namespace

std::string ReadKeyboardKeymap(std::uint32_t format, int fd, std::uint32_t size)
{
    const KeymapFd owned{fd};
    constexpr std::uint32_t kMaxKeymapBytes = 16U * 1024U * 1024U;
    struct stat info{};
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || fd < 0 || size < 2 || size > kMaxKeymapBytes ||
        fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || std::cmp_less(info.st_size, size))
    {
        return {};
    }
    // 复制提供的字节。fd 在回调内释放，文件被截断时读取可以安全失败。
    std::string text(size, '\0');
    std::size_t offset{};
    while (offset < text.size())
    {
        const auto remaining = std::span(text).subspan(offset);
        const auto count = pread(fd, remaining.data(), remaining.size(), static_cast<decltype(info.st_size)>(offset));
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count <= 0)
        {
            return {};
        }
        offset += static_cast<std::size_t>(count);
    }
    if (text.back() != '\0')
    {
        return {};
    }
    text.pop_back();
    if (text.contains('\0'))
    {
        return {};
    }
    return text;
}

void WindowState::DispatchKeyboard(KeyboardSample sample)
{
    if (Events.SeatName)
    {
        Events.DispatchSeat({
            .Seat = *Events.SeatName,
            .Capabilities = SeatCapabilities,
            .Sample = sample,
            .Actual = Events.Actual,
            .Time = KeyboardClock::now(),
        });
    }
}

void WindowState::SetKeyboardEntered(bool entered)
{
    if (KeyboardEntered == entered)
    {
        return;
    }
    KeyboardEntered = entered;
    if (!entered)
    {
        Clipboard.Serial.reset();
        DispatchKeyboard(KeyboardLeave{});
    }
    UpdateTextInput();
    Events.Actual.Focused = entered;
    Events.Notify(entered ? EventKind::kFocusGained : EventKind::kFocusLost);
    if (!entered)
    {
        RevokePointer(false);
    }
}

void WindowState::UpdateSeatCapabilities(std::uint32_t capabilities)
{
    if (!Events.SeatName)
    {
        return;
    }
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) == 0)
    {
        SetKeyboardEntered(false);
        Native.Keyboard.reset();
    }
    SeatCapabilities = capabilities;
    UpdatePointerCapability((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0);
    const NativeMessage message{.Seat = *Events.SeatName, .Capabilities = capabilities, .Actual = Events.Actual};
    if (Events.Sink == nullptr)
    {
        PendingSeat = message;
        // Open 期间还没有接收者。延迟取得键盘，直到可以按序发送样本。
        return;
    }
    Events.DispatchSeat(message);
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && !Native.Keyboard)
    {
        Native.Keyboard.reset(wl_seat_get_keyboard(Native.Seat.get()));
        if (!Native.Keyboard || wl_keyboard_add_listener(Native.Keyboard.get(), &kKeyboardEvents, this) < 0)
        {
            Native.Keyboard.reset();
            Events.Record(Fail(Failure::kRegistry));
        }
    }
}

void WindowState::RemoveSeat(std::uint32_t name)
{
    if (Events.SeatName != name)
    {
        return;
    }
    UpdateSeatCapabilities(0);
    Native.TextInput.reset();
    Text = {};
    Clipboard.Detach();
    PendingSeat.reset();
    static_cast<void>(Events.RemoveSeat(name));
    Native.Seat.reset();
}
} // namespace pg::window::detail
