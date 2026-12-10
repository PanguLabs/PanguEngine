#pragma once

#include <cstdint>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

// 平台宏用于在包含系统 SDK 前选择预处理分支。
// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#ifdef _WIN32
#define PG_PLATFORM_WINDOWS 1
#else
#define PG_PLATFORM_WINDOWS 0
#endif

#if defined(__linux__) && !defined(__ANDROID__)
#define PG_PLATFORM_LINUX 1
#else
#define PG_PLATFORM_LINUX 0
#endif

#if defined(__APPLE__) && TARGET_OS_OSX
#define PG_PLATFORM_MACOS 1
#else
#define PG_PLATFORM_MACOS 0
#endif

#ifdef __ANDROID__
#define PG_PLATFORM_ANDROID 1
#else
#define PG_PLATFORM_ANDROID 0
#endif

#if defined(__APPLE__) && TARGET_OS_IOS && !TARGET_OS_MACCATALYST
#define PG_PLATFORM_IOS 1
#else
#define PG_PLATFORM_IOS 0
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)

#if (PG_PLATFORM_WINDOWS + PG_PLATFORM_LINUX + PG_PLATFORM_MACOS + PG_PLATFORM_ANDROID + PG_PLATFORM_IOS) != 1
#error "Pangu requires exactly one supported target platform."
#endif

#define PG_PLATFORM_APPLE (PG_PLATFORM_MACOS || PG_PLATFORM_IOS)

namespace pg
{
enum class Platform : std::uint8_t
{
    kWindows,
    kLinux,
    kMacOS,
    kAndroid,
    kIOS,
};

#if PG_PLATFORM_WINDOWS
inline constexpr Platform kCurrentPlatform = Platform::kWindows;
#elif PG_PLATFORM_LINUX
inline constexpr Platform kCurrentPlatform = Platform::kLinux;
#elif PG_PLATFORM_MACOS
inline constexpr Platform kCurrentPlatform = Platform::kMacOS;
#elif PG_PLATFORM_ANDROID
inline constexpr Platform kCurrentPlatform = Platform::kAndroid;
#elif PG_PLATFORM_IOS
inline constexpr Platform kCurrentPlatform = Platform::kIOS;
#endif
} // namespace pg
