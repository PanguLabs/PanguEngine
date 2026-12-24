#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#ifdef __ANDROID__
struct AConfiguration;
struct AInputEvent;
struct ANativeWindow;
#endif

namespace pg::window::android
{
enum class Action : std::uint8_t
{
    kDown,
    kPointerDown,
    kMove,
    kPointerUp,
    kUp,
    kCancel,
};

enum class Phase : std::uint8_t
{
    kStart,
    kMove,
    kEnd,
    kCancel,
};

struct Point
{
    std::int32_t Id{};
    float X{};
    float Y{};
};

struct Motion
{
    std::int32_t Device{};
    Action Kind{};
    std::size_t Index{};
    std::span<const Point> Points;
    bool Canceled{};
};

struct Contact
{
    std::int32_t Device{};
    std::int32_t Id{};
    float X{};
    float Y{};
    Phase Kind{};
};

class TouchStream final
{
public:
    [[nodiscard]] PG_WINDOW_API Status Accept(const Motion& motion, float scale, std::vector<Contact>& out);
    PG_WINDOW_API void Reset() noexcept;

private:
    std::vector<Contact> Active;
};

struct Metrics
{
    std::uint32_t PixelWidth{};
    std::uint32_t PixelHeight{};
    float LogicalWidth{};
    float LogicalHeight{};
    float Scale{1.F};
};

#ifdef __ANDROID__
[[nodiscard]] PG_WINDOW_API Result<bool> ReadTouch(const AInputEvent& event, float scale, TouchStream& stream,
                                                   std::vector<Contact>& out);
[[nodiscard]] PG_WINDOW_API Metrics ReadMetrics(ANativeWindow& window, const AConfiguration& config) noexcept;
#endif
} // namespace pg::window::android
