#pragma once

#include <Result.h>
#include <array>
#include <cstdint>
#include <string>

namespace pg::app::detail
{
class DesktopEvents;

struct PadStick
{
    std::int16_t X{};
    std::int16_t Y{};
    bool operator==(const PadStick&) const = default;
};
struct PadSample
{
    bool Connected{};
    std::uint16_t Buttons{};
    PadStick LeftStick{};
    PadStick RightStick{};
    std::uint8_t LeftTrigger{};
    std::uint8_t RightTrigger{};
    std::string Name;
    std::uint16_t VendorId{};
    std::uint16_t ProductId{};
};
class GamepadSource
{
public:
    GamepadSource() = default;
    GamepadSource(const GamepadSource&) = delete;
    GamepadSource& operator=(const GamepadSource&) = delete;
    GamepadSource(GamepadSource&&) = delete;
    GamepadSource& operator=(GamepadSource&&) = delete;
    virtual ~GamepadSource() = default;
    [[nodiscard]] virtual Result<PadSample> Read(std::uint32_t slot) = 0;
};
class Win32GamepadSource final : public GamepadSource
{
public:
    [[nodiscard]] Result<PadSample> Read(std::uint32_t slot) override;
};
class GamepadPump final
{
public:
    [[nodiscard]] Status Poll(GamepadSource& source, DesktopEvents& events);

private:
    std::array<PadSample, 4> Previous{};
};
} // namespace pg::app::detail
