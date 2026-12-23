#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

struct wl_display;
struct wl_surface;

namespace pg::window::detail
{
// 借用仅在当前窗口关闭前有效。
struct NativeView
{
    NativeView() = default;
    [[nodiscard]] wl_display* GetDisplay() const noexcept { return Display; }
    [[nodiscard]] wl_surface* GetSurface() const noexcept { return Surface; }
    [[nodiscard]] PG_WINDOW_API bool WaitingForFrame() const noexcept;
    [[nodiscard]] PG_WINDOW_API bool OutsideOutputs() const noexcept;

    // 在宿主线程一次调用内，使用与 pixels 匹配的内容 buffer 完成附加和提交。
    // 回调不分派 Window 事件。返回 false 时不得留下新 buffer 的 attach 或 commit。
    [[nodiscard]] PG_WINDOW_API Status Present(Extent pixels, void* data, bool (*submit)(void*)) const;
    [[nodiscard]] PG_WINDOW_API Status CancelPendingPointer(bool capture, bool relative) const;

private:
    friend NativeView BorrowNative(const Window& window) noexcept;
    NativeView(wl_display* display, wl_surface* surface, WindowState& state) noexcept
        : Display(display)
        , Surface(surface)
        , State(&state)
    {
    }
    wl_display* Display{};
    wl_surface* Surface{};
    WindowState* State{};
};

using KeyboardClock = std::chrono::steady_clock;

struct KeyboardKeymap
{
    std::string_view Text;
};

struct KeyboardEnter
{
    std::span<const std::uint32_t> Held;
};

struct KeyboardLeave
{
};

struct KeyboardKey
{
    std::uint32_t Code{};
    bool Down{};
};

struct KeyboardModifiers
{
    std::uint32_t Depressed{};
    std::uint32_t Latched{};
    std::uint32_t Locked{};
    std::uint32_t Group{};
};

struct KeyboardRepeat
{
    std::int32_t Rate{};
    std::int32_t Delay{};
};

struct KeyboardTick
{
};

using KeyboardSample = std::variant<std::monostate, KeyboardKeymap, KeyboardEnter, KeyboardLeave, KeyboardKey,
                                    KeyboardModifiers, KeyboardRepeat, KeyboardTick>;

struct PointerPosition
{
    Point Position;
};

struct PointerButton
{
    std::uint32_t Code{};
    bool Down{};
};

struct PointerRelative
{
    Point Delta;
};

struct PointerAxis
{
    float Distance{};
    std::optional<std::int64_t> Steps{std::nullopt};
    std::optional<std::int64_t> Value120{std::nullopt};
};

struct PointerScroll
{
    PointerAxis Horizontal;
    PointerAxis Vertical;
};

struct PointerScrollBegin
{
};

struct PointerAdded
{
};

struct PointerRemoved
{
};

using PointerSample = std::variant<PointerPosition, PointerButton, PointerRelative, PointerScrollBegin, PointerScroll,
                                   PointerAdded, PointerRemoved>;

// 接管 fd，回调发出的文本仅借用到该次 OnMessage 返回。
[[nodiscard]] PG_WINDOW_API std::string ReadKeyboardKeymap(std::uint32_t format, int fd, std::uint32_t size);

struct TextBatch
{
    std::string Preedit;
    std::string Commit;
    std::uint32_t Anchor{};
    std::uint32_t Caret{};
};

struct NativeMessage
{
    std::uint32_t Seat{};
    std::uint32_t Capabilities{};
    KeyboardSample Sample{std::monostate{}};
    std::optional<PointerSample> Pointer{std::nullopt};
    const TextBatch* Text{};
    Metrics Actual{};
    KeyboardClock::time_point Time{KeyboardClock::duration::zero()};
};

class PG_WINDOW_API NativeEventSink : public EventSink
{
public:
    NativeEventSink() = default;
    NativeEventSink(const NativeEventSink&) = delete;
    NativeEventSink& operator=(const NativeEventSink&) = delete;
    NativeEventSink(NativeEventSink&&) = delete;
    NativeEventSink& operator=(NativeEventSink&&) = delete;

    // 在 Window 共享库中定义析构，使宿主和 Window 使用同一 RTTI。
    ~NativeEventSink() override;

    [[nodiscard]] virtual Status OnMessage(const NativeMessage& message) = 0;
    virtual void OnTextInputReset(const Metrics& /*actual*/) {}
    [[nodiscard]] virtual std::optional<KeyboardClock::time_point> NextKeyboardRepeat() const noexcept { return {}; }
};
} // namespace pg::window::detail
