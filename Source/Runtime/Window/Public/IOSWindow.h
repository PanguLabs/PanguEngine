#pragma once

#include <PanguWindowExport.h>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace pg::window::ios
{
struct Metrics
{
    double Width{};
    double Height{};
    double Scale{};
    std::uint32_t PixelWidth{};
    std::uint32_t PixelHeight{};
};

[[nodiscard]] PG_WINDOW_API Metrics Measure(double width, double height, double scale) noexcept;

enum class Phase : std::uint8_t
{
    kStart,
    kMove,
    kEnd,
    kCancel,
};

struct Contact
{
    std::uint64_t Id{};
    Phase Kind{};
    float X{};
    float Y{};
};

class TouchStream final
{
public:
    [[nodiscard]] PG_WINDOW_API std::optional<Contact> Accept(const void* token, Phase phase, float x, float y);
    PG_WINDOW_API void Reset() noexcept;

private:
    std::unordered_map<const void*, std::uint64_t> Active;
    std::uint64_t LastId{};
};
} // namespace pg::window::ios
