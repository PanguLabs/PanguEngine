#ifndef PG_PROJECT_GRAPHICS_HOST
#include "../Desktop/DesktopGame.h"
#include "../FixtureGraphics.h"
#include "../GraphicsApplication.h"
#include <WindowModule.h>
#include <array>

int main()
{
    pg::app::detail::DesktopGame window({});
    const std::array queries{pg::window::QueryWindowModule};
    return pg::app::detail::GraphicsExitCode(pg::app::detail::RunFixtureGraphics(window.FixturePlatform(), queries));
}
#endif
