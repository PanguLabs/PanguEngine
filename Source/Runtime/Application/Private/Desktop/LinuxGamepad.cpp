#include "LinuxGamepad.h"
#include "GamepadSource.h"

#include <Error.h>
#include <InputEvent.h>
#include <Result.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <expected>
#include <fcntl.h>
#include <iterator>
#include <libevdev/libevdev.h>
#include <libudev.h>
#include <limits>
#include <linux/input-event-codes.h>
#include <linux/input.h>
#include <memory>
#include <numeric>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace pg::app::detail
{
namespace
{
using Clock = std::chrono::steady_clock;

template <auto Destroy>
struct NativeDeleter
{
    void operator()(auto* item) const noexcept { Destroy(item); }
};

class DeviceFd final
{
public:
    explicit DeviceFd(const char* path)
        // O_RDONLY 不创建文件，open 不读取可变参数。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
        : Value(open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC))
    {
    }
    DeviceFd(const DeviceFd&) = delete;
    DeviceFd& operator=(const DeviceFd&) = delete;
    DeviceFd(DeviceFd&&) = delete;
    DeviceFd& operator=(DeviceFd&&) = delete;
    ~DeviceFd()
    {
        if (Value >= 0)
        {
            close(Value);
        }
    }
    [[nodiscard]] int Get() const noexcept { return Value; }

private:
    int Value;
};

class EvdevDevice final : public LinuxPadDevice
{
public:
    EvdevDevice(udev& context, const char* path)
        : Fd(path)
    {
        struct stat openedNode{};
        if (Fd.Get() < 0 || fstat(Fd.Get(), &openedNode) != 0 || !S_ISCHR(openedNode.st_mode))
        {
            return;
        }
        const std::unique_ptr<udev_device, NativeDeleter<udev_device_unref>> native{
            udev_device_new_from_devnum(&context, 'c', openedNode.st_rdev)};
        const char* syspath = native ? udev_device_get_syspath(native.get()) : nullptr;
        struct stat currentNode{};
        // 同一个 eventN 可被重新分配。确认查询 sysfs 时路径仍指向已打开的节点。
        if (syspath == nullptr || stat(path, &currentNode) != 0 || currentNode.st_dev != openedNode.st_dev ||
            currentNode.st_ino != openedNode.st_ino)
        {
            return;
        }
        libevdev* opened{};
        if (libevdev_new_from_fd(Fd.Get(), &opened) == 0)
        {
            Device.reset(opened);
            DeviceSyspath = syspath;
        }
    }

    [[nodiscard]] bool IsOpen() const noexcept { return Device != nullptr; }
    [[nodiscard]] std::string_view Syspath() const noexcept override { return DeviceSyspath; }
    [[nodiscard]] const libevdev& State() const override { return *Device; }
    [[nodiscard]] int NextEvent(unsigned flags, input_event& event) override
    {
        return libevdev_next_event(Device.get(), flags, &event);
    }

private:
    DeviceFd Fd;
    std::unique_ptr<libevdev, NativeDeleter<libevdev_free>> Device;
    std::string DeviceSyspath;
};

void RecordNode(udev_device& device, LinuxPadChangeKind kind, std::vector<LinuxPadChange>& changes)
{
    const char* path = udev_device_get_devnode(&device);
    const char* syspath = udev_device_get_syspath(&device);
    if (syspath == nullptr || (path == nullptr && kind != LinuxPadChangeKind::kRemoved) ||
        (path != nullptr && !std::string_view{path}.starts_with("/dev/input/event")))
    {
        return;
    }
    const char* joystick = udev_device_get_property_value(&device, "ID_INPUT_JOYSTICK");
    changes.push_back({
        .Kind = kind,
        .Node =
            {
                .Path = path != nullptr ? path : "",
                .Syspath = syspath,
                .Joystick = joystick != nullptr && std::string_view{joystick} == "1",
            },
    });
}

class UdevBackend final : public LinuxPadBackend
{
public:
    UdevBackend()
    {
        if (Context)
        {
            Monitor.reset(udev_monitor_new_from_netlink(Context.get(), "udev"));
        }
        // 先订阅再枚举，以免漏掉枚举期间的热插拔。
        if (Monitor && (udev_monitor_filter_add_match_subsystem_devtype(Monitor.get(), "input", nullptr) < 0 ||
                        udev_monitor_enable_receiving(Monitor.get()) < 0))
        {
            Monitor.reset();
        }
    }

    [[nodiscard]] std::vector<LinuxPadChange> Discover() override
    {
        std::vector<LinuxPadChange> changes;
        if (Context && !Enumerated)
        {
            Enumerate(changes);
        }
        if (Monitor)
        {
            using Device = std::unique_ptr<udev_device, NativeDeleter<udev_device_unref>>;
            while (Device event{udev_monitor_receive_device(Monitor.get())})
            {
                const char* action = udev_device_get_action(event.get());
                if (action == nullptr)
                {
                    continue;
                }
                const std::string_view name{action};
                if (name == "add")
                {
                    RecordNode(*event, LinuxPadChangeKind::kAdded, changes);
                }
                else if (name == "change")
                {
                    RecordNode(*event, LinuxPadChangeKind::kChanged, changes);
                }
                else if (name == "remove")
                {
                    RecordNode(*event, LinuxPadChangeKind::kRemoved, changes);
                }
            }
        }
        return changes;
    }

    [[nodiscard]] std::unique_ptr<LinuxPadDevice> Open(const std::string& path) override
    {
        auto device = std::make_unique<EvdevDevice>(*Context, path.c_str());
        if (!device->IsOpen())
        {
            return nullptr;
        }
        return device;
    }

private:
    void Enumerate(std::vector<LinuxPadChange>& changes)
    {
        const std::unique_ptr<udev_enumerate, NativeDeleter<udev_enumerate_unref>> scan{
            udev_enumerate_new(Context.get())};
        if (!scan || udev_enumerate_add_match_subsystem(scan.get(), "input") < 0 ||
            udev_enumerate_add_match_property(scan.get(), "ID_INPUT_JOYSTICK", "1") < 0 ||
            udev_enumerate_scan_devices(scan.get()) < 0)
        {
            return;
        }
        for (auto* entry = udev_enumerate_get_list_entry(scan.get()); entry != nullptr;
             entry = udev_list_entry_get_next(entry))
        {
            const std::unique_ptr<udev_device, NativeDeleter<udev_device_unref>> device{
                udev_device_new_from_syspath(Context.get(), udev_list_entry_get_name(entry))};
            if (device)
            {
                RecordNode(*device, LinuxPadChangeKind::kAdded, changes);
            }
        }
        std::ranges::sort(changes, {}, [](const auto& change) -> const auto& { return change.Node.Syspath; });
        Enumerated = true;
    }

    std::unique_ptr<udev, NativeDeleter<udev_unref>> Context{udev_new()};
    std::unique_ptr<udev_monitor, NativeDeleter<udev_monitor_unref>> Monitor;
    bool Enumerated{};
};

struct ButtonMapping
{
    input::GamepadButton Button;
    unsigned Code;
};

using enum input::GamepadButton;
constexpr std::array kButtons{
    ButtonMapping{.Button = kFaceSouth, .Code = BTN_SOUTH},
    ButtonMapping{.Button = kFaceEast, .Code = BTN_EAST},
    ButtonMapping{.Button = kFaceWest, .Code = BTN_WEST},
    ButtonMapping{.Button = kFaceNorth, .Code = BTN_NORTH},
    ButtonMapping{.Button = kLeftShoulder, .Code = BTN_TL},
    ButtonMapping{.Button = kRightShoulder, .Code = BTN_TR},
    ButtonMapping{.Button = kLeftStick, .Code = BTN_THUMBL},
    ButtonMapping{.Button = kRightStick, .Code = BTN_THUMBR},
    ButtonMapping{.Button = kDpadUp, .Code = BTN_DPAD_UP},
    ButtonMapping{.Button = kDpadDown, .Code = BTN_DPAD_DOWN},
    ButtonMapping{.Button = kDpadLeft, .Code = BTN_DPAD_LEFT},
    ButtonMapping{.Button = kDpadRight, .Code = BTN_DPAD_RIGHT},
    ButtonMapping{.Button = kStart, .Code = BTN_START},
    ButtonMapping{.Button = kBack, .Code = BTN_SELECT},
    ButtonMapping{.Button = kGuide, .Code = BTN_MODE},
};

bool HasFaceButton(const libevdev& device)
{
    constexpr std::array<unsigned, 4> kFaceCodes{BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH};
    return std::ranges::any_of(kFaceCodes,
                               [&](unsigned code) { return libevdev_has_event_code(&device, EV_KEY, code); });
}

int ReadButton(const libevdev& device, unsigned code) { return libevdev_get_event_value(&device, EV_KEY, code); }

const input_absinfo* AxisInfo(const libevdev& device, unsigned code)
{
    const auto* axis = libevdev_get_abs_info(&device, code);
    return axis != nullptr && axis->minimum < axis->maximum ? axis : nullptr;
}

std::int16_t ReadStick(const libevdev& device, unsigned code, bool invert = false)
{
    const auto* axis = AxisInfo(device, code);
    if (axis == nullptr)
    {
        return 0;
    }
    const std::int64_t min = axis->minimum;
    const std::int64_t max = axis->maximum;
    const auto center = std::midpoint(max, min);
    const auto position = std::clamp<std::int64_t>(axis->value, min, max) - center;
    if (position == 0)
    {
        return 0;
    }
    const auto range = position < 0 ? center - min : max - center;
    const auto direction = invert ? -position : position;
    constexpr std::int64_t kPositive = std::numeric_limits<std::int16_t>::max();
    constexpr std::int64_t kNegative = -static_cast<std::int64_t>(std::numeric_limits<std::int16_t>::min());
    return static_cast<std::int16_t>(direction * (direction < 0 ? kNegative : kPositive) / range);
}

std::uint8_t ReadTrigger(const libevdev& device, unsigned hat, unsigned analog, unsigned digital)
{
    constexpr std::int64_t kFull = std::numeric_limits<std::uint8_t>::max();
    const auto* axis = AxisInfo(device, hat);
    if (axis == nullptr)
    {
        axis = AxisInfo(device, analog);
    }
    if (axis == nullptr)
    {
        return ReadButton(device, digital) != 0 ? kFull : 0;
    }
    const std::int64_t min = axis->minimum;
    const std::int64_t max = axis->maximum;
    return static_cast<std::uint8_t>((std::clamp<std::int64_t>(axis->value, min, max) - min) * kFull / (max - min));
}

PadSample Sample(const libevdev& device)
{
    std::uint16_t buttons{};
    for (const auto& mapping : kButtons)
    {
        if (ReadButton(device, mapping.Code) != 0)
        {
            buttons |= GamepadButtonMask(mapping.Button);
        }
    }
    const auto applyHat = [&](unsigned axis, input::GamepadButton negative, input::GamepadButton positive)
    {
        if (const auto* state = AxisInfo(device, axis); state != nullptr && state->value != 0)
        {
            buttons |= GamepadButtonMask(state->value < 0 ? negative : positive);
        }
    };
    applyHat(ABS_HAT0X, kDpadLeft, kDpadRight);
    applyHat(ABS_HAT0Y, kDpadUp, kDpadDown);
    const auto applyShoulder = [&](unsigned axis, input::GamepadButton button)
    {
        if (const auto* state = AxisInfo(device, axis); state != nullptr && state->value > state->minimum)
        {
            buttons |= GamepadButtonMask(button);
        }
    };
    applyShoulder(ABS_HAT1Y, kLeftShoulder);
    applyShoulder(ABS_HAT1X, kRightShoulder);
    const char* name = libevdev_get_name(&device);
    return {
        .Connected = true,
        .Buttons = buttons,
        .LeftStick = {.X = ReadStick(device, ABS_X), .Y = ReadStick(device, ABS_Y, true)},
        .RightStick = {.X = ReadStick(device, ABS_RX), .Y = ReadStick(device, ABS_RY, true)},
        .LeftTrigger = ReadTrigger(device, ABS_HAT2Y, ABS_Z, BTN_TL2),
        .RightTrigger = ReadTrigger(device, ABS_HAT2X, ABS_RZ, BTN_TR2),
        .Name = name != nullptr ? name : "",
        .VendorId = static_cast<std::uint16_t>(libevdev_get_id_vendor(&device)),
        .ProductId = static_cast<std::uint16_t>(libevdev_get_id_product(&device)),
    };
}

[[nodiscard]] bool DrainReports(LinuxPadDevice& device, const auto& report)
{
    bool syncing{};
    input_event event{};
    for (;;)
    {
        const int status = device.NextEvent(syncing ? LIBEVDEV_READ_FLAG_SYNC : LIBEVDEV_READ_FLAG_NORMAL, event);
        if (status == LIBEVDEV_READ_STATUS_SYNC)
        {
            syncing = true;
            continue;
        }
        if (status == LIBEVDEV_READ_STATUS_SUCCESS)
        {
            if (event.type == EV_SYN && event.code == SYN_REPORT)
            {
                report(false);
            }
            continue;
        }
        if (status == -EAGAIN && syncing)
        {
            // 同步事件是修正快照的差值；一次性交付基线使共享回中门控生效。
            report(true);
            syncing = false;
            continue;
        }
        if (status != -EINTR)
        {
            return status == -EAGAIN;
        }
    }
}
} // namespace

struct LinuxGamepadSource::Impl
{
    struct Slot
    {
        LinuxPadNode Node;
        std::unique_ptr<LinuxPadDevice> Device;
        PadSample Current;
    };

    struct Candidate
    {
        LinuxPadNode Node;
        Clock::time_point RetryAt;
    };

    explicit Impl(std::unique_ptr<LinuxPadBackend> backend)
        : Backend(std::move(backend))
    {
    }

    void Disconnect(std::uint32_t slot, std::vector<PadReport>& reports)
    {
        auto& pad = Slots.at(slot);
        pad.Device.reset();
        pad.Current = {};
        reports.push_back({.Slot = slot, .Sample = {}});
    }

    void Publish(std::uint32_t slot, bool baseline, std::vector<PadReport>& reports)
    {
        auto& pad = Slots.at(slot);
        auto sample = Sample(pad.Device->State());
        if (baseline || sample != pad.Current)
        {
            pad.Current = std::move(sample);
            reports.push_back({.Slot = slot, .Sample = pad.Current, .Baseline = baseline});
        }
    }

    void ApplyChange(LinuxPadChange change, std::vector<PadReport>& reports)
    {
        const auto samePath = [&](const LinuxPadNode& node) { return node.Path == change.Node.Path; };
        const auto sameDevice = [&](const LinuxPadNode& node)
        { return node.Syspath == change.Node.Syspath && (change.Node.Path.empty() || samePath(node)); };
        const bool removed = change.Kind == LinuxPadChangeKind::kRemoved;
        for (std::uint32_t slot = 0; slot < Slots.size(); ++slot)
        {
            const auto& pad = Slots.at(slot);
            if (pad.Device && (removed ? sameDevice(pad.Node) : samePath(pad.Node)))
            {
                if (change.Kind == LinuxPadChangeKind::kChanged && change.Node.Joystick && sameDevice(pad.Node))
                {
                    return;
                }
                Disconnect(slot, reports);
                break;
            }
        }
        std::erase_if(Pending, [&](const auto& candidate)
                      { return removed ? sameDevice(candidate.Node) : samePath(candidate.Node); });
        if (!removed && change.Node.Joystick)
        {
            // 先让回到原路径的设备尝试占回槽位，再安排同期出现的新设备。
            const bool known = std::ranges::any_of(Slots, [&](const Slot& pad) { return samePath(pad.Node); });
            Pending.insert(known ? Pending.begin() : Pending.end(), {.Node = std::move(change.Node), .RetryAt = {}});
        }
    }

    void Drain(std::uint32_t slot, std::vector<PadReport>& reports)
    {
        auto& pad = Slots.at(slot);
        if (pad.Device && !DrainReports(*pad.Device, [&](bool baseline) { Publish(slot, baseline, reports); }))
        {
            Disconnect(slot, reports);
        }
    }

    void ConnectPending(std::vector<PadReport>& reports)
    {
        constexpr auto kRetryDelay = std::chrono::seconds{1};
        const auto now = Clock::now();
        for (auto entry = Pending.begin(); entry != Pending.end();)
        {
            auto* free = std::ranges::find_if(Slots, [&](const Slot& pad)
                                              { return !pad.Device && pad.Node.Path == entry->Node.Path; });
            if (free == Slots.end())
            {
                free = std::ranges::find_if(Slots, [](const Slot& pad) { return !pad.Device; });
            }
            if (free == Slots.end())
            {
                break;
            }
            if (entry->RetryAt > now)
            {
                ++entry;
                continue;
            }
            auto device = Backend->Open(entry->Node.Path);
            if (device && device->Syspath() == entry->Node.Syspath)
            {
                if (!HasFaceButton(device->State()))
                {
                    entry = Pending.erase(entry);
                    continue;
                }
                // 起始状态可能已经包含积压报告中的变化。先读至 EAGAIN，再发布唯一的连接基线。
                if (DrainReports(*device, [](bool) {}))
                {
                    free->Device = std::move(device);
                    free->Node = std::move(entry->Node);
                    Publish(static_cast<std::uint32_t>(std::distance(Slots.begin(), free)), true, reports);
                    entry = Pending.erase(entry);
                    continue;
                }
            }
            // ACL 可能随会话改变，路径复用也可能先于 udev 通知到达。
            entry->RetryAt = now + kRetryDelay;
            ++entry;
        }
    }

    std::unique_ptr<LinuxPadBackend> Backend;
    std::array<Slot, kGamepadSlotCount> Slots;
    std::vector<Candidate> Pending;
};

LinuxGamepadSource::LinuxGamepadSource()
    : LinuxGamepadSource(std::make_unique<UdevBackend>())
{
}
LinuxGamepadSource::LinuxGamepadSource(std::unique_ptr<LinuxPadBackend> backend)
    : State(std::make_unique<Impl>(std::move(backend)))
{
}
LinuxGamepadSource::~LinuxGamepadSource() = default;

Result<PadSample> LinuxGamepadSource::Read(std::uint32_t slot)
{
    if (slot >= State->Slots.size())
    {
        constexpr auto kGamepadDomain = ErrorDomainId::Constant<0x70672e706164ULL>();
        return std::unexpected(Error{kGamepadDomain, EINVAL});
    }
    return State->Slots.at(slot).Current;
}

Result<std::vector<PadReport>> LinuxGamepadSource::ReadBatch()
{
    std::vector<PadReport> reports;
    for (auto& change : State->Backend->Discover())
    {
        State->ApplyChange(std::move(change), reports);
    }
    for (std::uint32_t slot = 0; slot < State->Slots.size(); ++slot)
    {
        State->Drain(slot, reports);
    }
    State->ConnectPending(reports);
    return reports;
}
} // namespace pg::app::detail
