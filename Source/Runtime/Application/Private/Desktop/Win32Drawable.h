#pragma once
#include "DesktopSurface.h"

namespace pg::window
{
class Window;
}
namespace pg::app::detail
{
[[nodiscard]] Result<Drawable> BorrowDrawable(const window::Window& window) noexcept;
}
