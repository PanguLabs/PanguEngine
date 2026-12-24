#pragma once

#include <Window.h>
#include <WindowTypes.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace pg::window::detail
{
// 仅供主线程在当前窗口代次内借用，Close 前必须先释放渲染绑定。
struct NativeView
{
    void* View{};
    void* Layer{};
};

[[nodiscard]] PG_WINDOW_API std::optional<Extent> BackingSize(double width, double height) noexcept;

enum class KeyAction : std::uint8_t
{
    kDown,
    kUp,
    kModifiers,
};

struct KeySample
{
    std::uint16_t Code{};
    KeyAction Action{};
    std::uint64_t Modifiers{};
    char32_t Character{};
    bool Repeat{};
    bool ConsumedByIme{};
};

struct PointerMotion
{
    Point Position;
    Point Delta;
};

struct PointerButton
{
    std::uint32_t Number{};
    bool Down{};
};

struct PointerScroll
{
    Point Delta;
};

enum class TextAction : std::uint8_t
{
    kBegin,
    kMarked,
    kCommit,
    kCancel,
};

struct TextSample
{
    TextAction Action{};
    std::uint64_t Session{};
    std::string Text{};
    // 组合选区使用 UTF-8 字节偏移。
    std::uint32_t Anchor{};
    std::uint32_t Caret{};
};

struct Utf16Range
{
    std::size_t Start{};
    std::size_t Length{};
};

struct EncodedText
{
    std::string Text;
    std::uint32_t Anchor{};
    std::uint32_t Caret{};
};

[[nodiscard]] PG_WINDOW_API std::optional<EncodedText> EncodeText(std::u16string_view text, Utf16Range range);

using NativeSample = std::variant<KeySample, PointerMotion, PointerButton, PointerScroll, TextSample>;

struct NativeMessage
{
    NativeSample Sample;
    Metrics Actual;
};

class PG_WINDOW_API NativeEventSink : public EventSink
{
public:
    NativeEventSink() = default;
    NativeEventSink(const NativeEventSink&) = delete;
    NativeEventSink& operator=(const NativeEventSink&) = delete;
    NativeEventSink(NativeEventSink&&) = delete;
    NativeEventSink& operator=(NativeEventSink&&) = delete;
    ~NativeEventSink() override;
    [[nodiscard]] virtual Status OnMessage(const NativeMessage& message) = 0;
    virtual void OnTextInputReset(const Metrics& /*actual*/) {}
};

[[nodiscard]] constexpr Point ContentPoint(Point point, Point boundsOrigin, float boundsHeight) noexcept
{
    return {.X = point.X - boundsOrigin.X, .Y = boundsHeight - (point.Y - boundsOrigin.Y)};
}
} // namespace pg::window::detail
