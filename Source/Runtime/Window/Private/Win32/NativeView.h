#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <Window.h>
#include <WindowTypes.h>
#include <cstdint>
#include <windows.h> // IWYU pragma: keep

namespace pg::window::detail
{
struct NativeView
{
    HWND Handle{};
};

// 参数只在当前 OnMessage 调用期间有效，含指针的消息须在返回前解码。
struct NativeMessage
{
    HWND Handle{};
    UINT Id{};
    WPARAM WParam{};
    LPARAM LParam{};
    LPARAM ExtraInfo{};
    Metrics Actual{};
    bool TextEnabled{};
};

class NativeEventSink : public EventSink
{
public:
    [[nodiscard]] virtual Status OnMessage(const NativeMessage& message) = 0;
    virtual void OnTextInputReset(const Metrics& /*actual*/) {}
};

[[nodiscard]] PG_WINDOW_API Metrics MeasureClient(Extent pixels, std::uint32_t dpi) noexcept;
[[nodiscard]] PG_WINDOW_API Point ClientPoint(Point pixels, float scale) noexcept;
} // namespace pg::window::detail
