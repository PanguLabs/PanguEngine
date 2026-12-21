#pragma once

#include <cstdint>
#include <string>
#include <variant>

namespace pg::window
{
// 宿主与 Window 模块按值交换设置，保留已发布类型的底层宽度。
// NOLINTNEXTLINE(performance-enum-size)
enum class Mode : int
{
    kWindowed,
    kBorderless,
};

struct Extent
{
    std::uint32_t Width{};
    std::uint32_t Height{};
    bool operator==(const Extent&) const = default;
};

struct Point
{
    float X{};
    float Y{};
    bool operator==(const Point&) const = default;
};

struct Capture
{
    bool Enabled{};
};
struct RelativeMouse
{
    bool Enabled{};
};
using Control = std::variant<std::string, Extent, Mode, Capture, RelativeMouse>;

struct Capabilities
{
    bool Title{};
    bool Size{};
    bool Display{};
    bool Capture{};
    bool Relative{};
    bool Cursor{};
    bool Clipboard{};
};

enum class CursorShape : std::uint8_t
{
    kArrow,
    kText,
    kHand,
    kResizeHorizontal,
    kResizeVertical,
    kResizeNwSe,
    kResizeNeSw,
    kForbidden,
};

struct Settings
{
    std::string Title{"Pangu Application"};
    Extent Content{.Width = 720, .Height = 480};
    Mode Display{Mode::kWindowed};
    bool Resizable{true};
    bool operator==(const Settings&) const = default;
};
} // namespace pg::window
