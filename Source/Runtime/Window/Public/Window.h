#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <WindowTypes.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace pg::window
{
enum class Role : std::uint8_t
{
    kGame,
    kEditor,
};
enum class DialogChoice : std::uint8_t
{
    kSave,
    kDiscard,
    kCancel,
};
enum class EventKind : std::uint8_t
{
    kCloseRequested,
    kFocusGained,
    kFocusLost,
    kMinimized,
    kRestored,
    kResized,
    kDpiChanged,
    kCaptureLost,
    kSurfaceInvalidated,
    kConfirmation,
};

struct Metrics
{
    std::uint64_t Id{};
    Extent Content{};
    Extent Framebuffer{};
    float Scale{1.0F};
    Mode Display{Mode::kWindowed};
    bool Focused{};
    bool Minimized{};
    bool Captured{};
    bool Relative{};
};

enum class Outcome : std::uint8_t
{
    kSucceeded,
    kFailed,
    kUnsupported,
};
struct Confirmation
{
    std::uint64_t Token{};
    Metrics Actual;
    window::Outcome Outcome{};
};

struct WindowEvent
{
    std::uint64_t NativeGeneration{};
    Metrics Actual;
    EventKind Kind{};
    std::chrono::steady_clock::time_point Timestamp;
    std::optional<Confirmation> Ack{std::nullopt};
};

// 同步回调只复制并排队事件；接收者必须存活到 Close 完成。
class EventSink
{
public:
    EventSink() = default;
    EventSink(const EventSink&) = delete;
    EventSink& operator=(const EventSink&) = delete;
    EventSink(EventSink&&) = delete;
    EventSink& operator=(EventSink&&) = delete;
    virtual ~EventSink() = default;
    [[nodiscard]] virtual Status OnWindow(const WindowEvent& event) = 0;
};

class Window;
namespace detail
{
struct WindowState;
struct NativeView;
[[nodiscard]] PG_WINDOW_API NativeView BorrowNative(const Window& window) noexcept;
} // namespace detail

// 原生操作和析构均在构造此对象的宿主线程执行。
class PG_WINDOW_API Window final
{
public:
    Window();
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    Window(Window&&) = delete;
    Window& operator=(Window&&) = delete;

    [[nodiscard]] Status Open(const Settings& settings, Role role, EventSink& sink);
    [[nodiscard]] Status Pump();
    [[nodiscard]] Status Wait(std::chrono::milliseconds maximum);
    [[nodiscard]] Metrics Current() const noexcept;
    [[nodiscard]] Capabilities Supported() const noexcept;
    [[nodiscard]] Status Apply(std::uint64_t token, const Control& control);
    [[nodiscard]] Status SetCursor(CursorShape shape, bool visible);
    [[nodiscard]] Result<std::string> ReadClipboard();
    [[nodiscard]] Status WriteClipboard(std::string_view text);
    [[nodiscard]] Status Close();
    [[nodiscard]] Result<DialogChoice> ConfirmUnsaved(std::string_view message);
    [[nodiscard]] Status ShowError(std::string_view message);
    [[nodiscard]] Status SetTextInput(bool enabled, Point caret, float lineHeight);

private:
    friend detail::NativeView detail::BorrowNative(const Window& window) noexcept;
    std::unique_ptr<detail::WindowState> State;
};
} // namespace pg::window
