#include "../Desktop/DesktopGame.h"
#include "../FixtureGraphics.h"
#include <WindowModule.h>
#include <array>

int main()
{
    @autoreleasepool
    {
        pg::app::detail::DesktopGame window({});
        const std::array queries{pg::window::QueryWindowModule};
        return pg::app::detail::GraphicsExitCode(
            pg::app::detail::RunFixtureGraphics(window.FixturePlatform(), queries));
    }
}
