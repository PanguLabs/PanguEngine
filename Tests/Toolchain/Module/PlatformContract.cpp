#include <PanguPlatform.h>

static_assert(PG_TEST_EXPECTED_PLATFORM == 1);
static_assert(PG_PLATFORM_WINDOWS + PG_PLATFORM_LINUX + PG_PLATFORM_MACOS + PG_PLATFORM_ANDROID + PG_PLATFORM_IOS == 1);
static_assert(PG_PLATFORM_APPLE == (PG_PLATFORM_MACOS || PG_PLATFORM_IOS));
static_assert(PG_PLATFORM_WINDOWS == static_cast<int>(pg::kCurrentPlatform == pg::Platform::kWindows));
static_assert(PG_PLATFORM_LINUX == static_cast<int>(pg::kCurrentPlatform == pg::Platform::kLinux));
static_assert(PG_PLATFORM_MACOS == static_cast<int>(pg::kCurrentPlatform == pg::Platform::kMacOS));
static_assert(PG_PLATFORM_ANDROID == static_cast<int>(pg::kCurrentPlatform == pg::Platform::kAndroid));
static_assert(PG_PLATFORM_IOS == static_cast<int>(pg::kCurrentPlatform == pg::Platform::kIOS));
