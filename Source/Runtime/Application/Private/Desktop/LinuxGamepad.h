#pragma once

#include "GamepadSource.h"
#include <Result.h>
#include <cstdint>
#include <linux/input.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct libevdev;

namespace pg::app::detail
{
struct LinuxPadNode
{
    std::string Path;
    std::string Syspath;
    bool Joystick{};
};

enum class LinuxPadChangeKind : std::uint8_t
{
    kAdded,
    kChanged,
    kRemoved,
};

struct LinuxPadChange
{
    LinuxPadChangeKind Kind{};
    LinuxPadNode Node;
};

class LinuxPadDevice
{
public:
    LinuxPadDevice() = default;
    LinuxPadDevice(const LinuxPadDevice&) = delete;
    LinuxPadDevice& operator=(const LinuxPadDevice&) = delete;
    LinuxPadDevice(LinuxPadDevice&&) = delete;
    LinuxPadDevice& operator=(LinuxPadDevice&&) = delete;
    virtual ~LinuxPadDevice() = default;
    [[nodiscard]] virtual std::string_view Syspath() const noexcept = 0;
    [[nodiscard]] virtual const libevdev& State() const = 0;
    // 返回 libevdev 状态码，回放也使用同一组标志和事件。
    [[nodiscard]] virtual int NextEvent(unsigned flags, input_event& event) = 0;
};

class LinuxPadBackend
{
public:
    LinuxPadBackend() = default;
    LinuxPadBackend(const LinuxPadBackend&) = delete;
    LinuxPadBackend& operator=(const LinuxPadBackend&) = delete;
    LinuxPadBackend(LinuxPadBackend&&) = delete;
    LinuxPadBackend& operator=(LinuxPadBackend&&) = delete;
    virtual ~LinuxPadBackend() = default;
    [[nodiscard]] virtual std::vector<LinuxPadChange> Discover() = 0;
    [[nodiscard]] virtual std::unique_ptr<LinuxPadDevice> Open(const std::string& path) = 0;
};

class LinuxGamepadSource final : public GamepadSource
{
public:
    LinuxGamepadSource();
    explicit LinuxGamepadSource(std::unique_ptr<LinuxPadBackend> backend);
    LinuxGamepadSource(const LinuxGamepadSource&) = delete;
    LinuxGamepadSource& operator=(const LinuxGamepadSource&) = delete;
    LinuxGamepadSource(LinuxGamepadSource&&) = delete;
    LinuxGamepadSource& operator=(LinuxGamepadSource&&) = delete;
    ~LinuxGamepadSource() override;

    // ReadBatch 推进设备，Read 返回槽位最新完成的快照。
    [[nodiscard]] Result<PadSample> Read(std::uint32_t slot) override;
    [[nodiscard]] Result<std::vector<PadReport>> ReadBatch() override;

private:
    struct Impl;
    std::unique_ptr<Impl> State;
};
} // namespace pg::app::detail
