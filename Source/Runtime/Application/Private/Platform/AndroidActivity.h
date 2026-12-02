#pragma once

#include <Result.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>

namespace pg::app::detail
{
class GraphicsApplicationPlatform;

using AndroidActivityEntry = Status(const ANativeActivity&, GraphicsApplicationPlatform&) noexcept;
void RunAndroidActivity(android_app& app, AndroidActivityEntry& entry) noexcept;
} // namespace pg::app::detail
