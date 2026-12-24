#pragma once

#include <InputEvent.h>
#include <PanguPlatform.h>
#include <Result.h>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pg::app::detail
{
class DesktopEvents;
inline constexpr std::uint32_t kGamepadSlotCount = 4;

[[nodiscard]] constexpr std::uint16_t GamepadButtonMask(input::GamepadButton button) noexcept
{
    return static_cast<std::uint16_t>(1U << std::to_underlying(button));
}

struct PadStick
{
    std::int16_t X{};
    std::int16_t Y{};
    bool operator==(const PadStick&) const = default;
};
struct PadSample
{
    bool Connected{};
    // 每位对应 GamepadButton 的枚举值。
    std::uint16_t Buttons{};
    PadStick LeftStick{};
    PadStick RightStick{};
    std::uint8_t LeftTrigger{};
    std::uint8_t RightTrigger{};
    std::string Name;
    std::uint16_t VendorId{};
    std::uint16_t ProductId{};
    bool operator==(const PadSample&) const = default;
};
struct PadReport
{
    std::uint32_t Slot{};
    PadSample Sample;
    bool Baseline{};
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
    [[nodiscard]] virtual Result<std::vector<PadReport>> ReadBatch();
};
class Win32GamepadSource final : public GamepadSource
{
public:
    [[nodiscard]] Result<PadSample> Read(std::uint32_t slot) override;
};
#ifdef __linux__
class LinuxGamepadSource;
using PlatformGamepadSource = LinuxGamepadSource;
#elif PG_PLATFORM_MACOS
class MacGamepadSource;
using PlatformGamepadSource = MacGamepadSource;
#else
using PlatformGamepadSource = Win32GamepadSource;
#endif

class GamepadPump final
{
public:
    [[nodiscard]] Status Poll(GamepadSource& source, DesktopEvents& events);

private:
    std::array<PadSample, kGamepadSlotCount> Previous{};
};
} // namespace pg::app::detail
