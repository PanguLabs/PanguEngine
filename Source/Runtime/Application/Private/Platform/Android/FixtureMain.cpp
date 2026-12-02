#include "../../FixtureGraphics.h"
#include "../AndroidActivity.h"
#include <Result.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>

namespace
{
pg::Status RunFixture(const ANativeActivity& /*activity*/,
                      pg::app::detail::GraphicsApplicationPlatform& platform) noexcept
{
    return pg::app::detail::RunFixtureGraphics(platform);
}
} // namespace

extern "C" void android_main(android_app* app) { pg::app::detail::RunAndroidActivity(*app, RunFixture); }
