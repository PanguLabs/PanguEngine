#include "../Input/InputFixture.h"
#include "DesktopEvents.h"
#include "GamepadSource.h"
#include "LinuxGamepad.h"
#include <InputAction.h>
#include <InputEvent.h>
#include <InputMapping.h>
#include <cerrno>
#include <cstdint>
#include <deque>
#include <functional>
#include <gtest/gtest.h>
#include <initializer_list>
#include <libevdev/libevdev.h>
#include <linux/input-event-codes.h>
#include <linux/input.h>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::app::detail
{
namespace
{
using namespace input;
using namespace input::test;

constexpr LinuxPadChangeKind kAdd = LinuxPadChangeKind::kAdded;
constexpr LinuxPadChangeKind kChange = LinuxPadChangeKind::kChanged;
constexpr LinuxPadChangeKind kRemove = LinuxPadChangeKind::kRemoved;
constexpr DeviceId kFirstSlot = 16;
constexpr DeviceId kSecondSlot = 17;

struct Recording
{
    std::unique_ptr<libevdev, decltype(&libevdev_free)> State{libevdev_new(), libevdev_free};
    std::deque<input_event> Normal;
    std::deque<input_event> Sync;
    int OpenError{};
    int ReadError{};
};

class RecordedDevice final : public LinuxPadDevice
{
public:
    RecordedDevice(Recording& recording, std::string_view syspath)
        : Recorded(recording)
        , DeviceSyspath(syspath)
    {
    }

    [[nodiscard]] std::string_view Syspath() const noexcept override { return DeviceSyspath; }
    [[nodiscard]] const libevdev& State() const override { return *Recorded.get().State; }
    int NextEvent(unsigned flags, input_event& event) override
    {
        auto& recording = Recorded.get();
        if (recording.ReadError != 0)
        {
            return -recording.ReadError;
        }
        const bool syncing = flags == LIBEVDEV_READ_FLAG_SYNC;
        auto& queue = syncing ? recording.Sync : recording.Normal;
        if (queue.empty())
        {
            return -EAGAIN;
        }
        event = queue.front();
        queue.pop_front();
        if (event.type == EV_ABS || event.type == EV_KEY)
        {
            EXPECT_EQ(libevdev_set_event_value(recording.State.get(), event.type, event.code, event.value), 0);
        }
        return syncing || (event.type == EV_SYN && event.code == SYN_DROPPED) ? LIBEVDEV_READ_STATUS_SYNC
                                                                              : LIBEVDEV_READ_STATUS_SUCCESS;
    }

private:
    std::reference_wrapper<Recording> Recorded;
    std::string DeviceSyspath;
};

class RecordedBackend final : public LinuxPadBackend
{
public:
    std::vector<LinuxPadChange> Discover() override
    {
        ++Polls;
        return std::exchange(Changes, {});
    }

    std::unique_ptr<LinuxPadDevice> Open(const std::string& path) override
    {
        Opened.push_back(path);
        const auto& syspath = PathOwners.at(path);
        auto& recording = Devices.at(syspath);
        return recording.OpenError == 0 ? std::make_unique<RecordedDevice>(recording, syspath) : nullptr;
    }

    std::map<std::string, Recording> Devices;
    std::map<std::string, std::string> PathOwners;
    std::vector<LinuxPadChange> Changes;
    std::vector<std::string> Opened;
    unsigned Polls{};
};

constexpr input_event kReport{.time = {}, .type = EV_SYN, .code = SYN_REPORT, .value = 0};
constexpr input_event kDropped{.time = {}, .type = EV_SYN, .code = SYN_DROPPED, .value = 0};

constexpr input_event Button(std::uint16_t code, bool down)
{
    return {.time = {}, .type = EV_KEY, .code = code, .value = down ? 1 : 0};
}
constexpr input_event Axis(std::uint16_t code, int value)
{
    return {.time = {}, .type = EV_ABS, .code = code, .value = value};
}

void Replay(Recording& recording, std::initializer_list<input_event> events)
{
    recording.Normal.insert(recording.Normal.end(), events);
}

void EnableAxis(const Recording& recording, unsigned code, int value, int min, int max)
{
    const input_absinfo range{.value = value, .minimum = min, .maximum = max, .fuzz = 0, .flat = 0, .resolution = 0};
    ASSERT_EQ(libevdev_enable_event_code(recording.State.get(), EV_ABS, code, &range), 0);
}

void EnableButton(const Recording& recording, unsigned code, bool down = false)
{
    ASSERT_EQ(libevdev_enable_event_code(recording.State.get(), EV_KEY, code, nullptr), 0);
    ASSERT_EQ(libevdev_set_event_value(recording.State.get(), EV_KEY, code, down ? 1 : 0), 0);
}

struct LinuxGamepad : InputFixture
{
    LinuxGamepad()
        : LinuxGamepad(std::make_unique<RecordedBackend>())
    {
    }

    Recording& AddDevice(const char* name, const char* path, const char* syspath, bool joystick = true) const
    {
        auto& device = Backend->Devices[syspath];
        libevdev_set_name(device.State.get(), name);
        Backend->PathOwners.insert_or_assign(path, syspath);
        Change(kAdd, path, syspath, joystick);
        return device;
    }

    void Change(LinuxPadChangeKind kind, const char* path, const char* syspath, bool joystick = false) const
    {
        Backend->Changes.push_back({.Kind = kind, .Node = {.Path = path, .Syspath = syspath, .Joystick = joystick}});
    }

    void Poll()
    {
        const auto previous = Backend->Polls;
        ASSERT_TRUE(Events.PollGamepads(Source));
        EXPECT_EQ(Backend->Polls, previous + 1U);
        for (auto& item : Events.Drain())
        {
            auto& event = std::get<Event>(item);
            EXPECT_FALSE(event.WindowId);
            ASSERT_TRUE(System.Submit(std::move(event), Id));
        }
    }

    RecordedBackend* Backend;
    LinuxGamepadSource Source;
    DesktopEvents Events;

private:
    explicit LinuxGamepad(std::unique_ptr<RecordedBackend> backend)
        : Backend(backend.get())
        , Source(std::move(backend))
    {
    }
};

TEST_F(LinuxGamepad, Snapshot)
{
    Open({
        Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth),
        Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE),
        StickAxis(Component::kX, Component::kX, 1.F, 0.2F),
    });
    auto& first = AddDevice("held pad", "/dev/input/event9", "/sys/held");
    constexpr int kVendor = 0x1234;
    constexpr int kProduct = 0x5678;
    libevdev_set_id_vendor(first.State.get(), kVendor);
    libevdev_set_id_product(first.State.get(), kProduct);
    EnableButton(first, BTN_SOUTH, true);
    EnableAxis(first, ABS_HAT0X, -1, -1, 1);
    EnableAxis(first, ABS_HAT0Y, 1, -1, 1);
    EnableAxis(first, ABS_X, 255, 0, 255);
    EnableAxis(first, ABS_Y, -100, -100, 100);
    EnableAxis(first, ABS_RX, -100, -100, 100);
    EnableAxis(first, ABS_RY, 100, -100, 100);
    EnableAxis(first, ABS_Z, 10, 10, 110);
    EnableAxis(first, ABS_RZ, 110, 10, 110);
    const auto& second = AddDevice("other pad", "/dev/input/event8", "/sys/other");
    EnableButton(second, BTN_SOUTH);
    EnableButton(second, BTN_DPAD_UP, true);
    EnableButton(second, BTN_TL2, true);
    EnableButton(second, BTN_MODE, true);
    EnableAxis(second, ABS_HAT2X, 25, 0, 50);
    Poll();
    const auto initial = System.BeginStep(Id);
    ASSERT_TRUE(initial);
    const auto events = initial->RawEvents();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events.front().DeviceId, kFirstSlot);
    EXPECT_EQ(events.back().DeviceId, kSecondSlot);
    const auto& sample = std::get<DeviceConnectedEvent>(events.front().Payload).Sample;
    EXPECT_EQ(sample.Name, "held pad");
    EXPECT_EQ(sample.VendorId, kVendor);
    EXPECT_EQ(sample.ProductId, kProduct);
    EXPECT_EQ(initial->PressCount(kInteract), 0U);
    EXPECT_EQ(initial->Value(kMove), Axis2{});
    ASSERT_TRUE(System.EndStep(Id));

    const auto snapshot = Source.Read(0);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->Buttons, static_cast<unsigned>(GamepadButtonMask(GamepadButton::kFaceSouth)) |
                                     GamepadButtonMask(GamepadButton::kDpadLeft) |
                                     GamepadButtonMask(GamepadButton::kDpadDown));
    EXPECT_EQ(snapshot->LeftStick, (PadStick{.X = 32767, .Y = 32767}));
    EXPECT_EQ(snapshot->RightStick, (PadStick{.X = -32768, .Y = -32768}));
    EXPECT_EQ(snapshot->LeftTrigger, 0);
    EXPECT_EQ(snapshot->RightTrigger, 255);
    const auto other = Source.Read(1);
    ASSERT_TRUE(other);
    EXPECT_EQ(other->Buttons, static_cast<unsigned>(GamepadButtonMask(GamepadButton::kDpadUp)) |
                                  GamepadButtonMask(GamepadButton::kGuide));
    EXPECT_EQ(other->LeftTrigger, 255);
    EXPECT_EQ(other->RightTrigger, 127);

    Replay(first, {Button(BTN_SOUTH, false), Axis(ABS_X, 128), Axis(ABS_Y, 0), kReport});
    Poll();
    Replay(first, {Button(BTN_SOUTH, true), Axis(ABS_X, 255), kReport});
    Poll();
    Poll();
    const auto active = System.BeginStep(Id);
    ASSERT_TRUE(active);
    EXPECT_EQ(active->PressCount(kInteract), 1U);
    EXPECT_EQ(active->Value(kMove), (Axis2{.X = 1.F, .Y = 0.F}));
    ASSERT_TRUE(System.EndStep(Id));

    Key(PhysicalKey::kE, true);
    Change(kRemove, "/dev/input/event9", "/sys/held");
    Poll();
    const auto unplugged = System.BeginStep(Id);
    ASSERT_TRUE(unplugged);
    EXPECT_TRUE(unplugged->Held(kInteract));
    EXPECT_FALSE(unplugged->Canceled(kInteract));
    EXPECT_EQ(unplugged->Value(kMove), Axis2{});
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(LinuxGamepad, Resync)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    const auto& keyboard = AddDevice("keyboard", "/dev/input/event1", "/sys/keyboard", false);
    EnableButton(keyboard, KEY_E);
    const auto& mislabeled = AddDevice("mislabeled keyboard", "/dev/input/event4", "/sys/mislabeled");
    EnableButton(mislabeled, KEY_E);
    auto& denied = AddDevice("denied pad", "/dev/input/event2", "/sys/denied");
    denied.OpenError = EACCES;
    const auto& original = AddDevice("original pad", "/dev/input/event3", "/sys/original");
    EnableButton(original, BTN_SOUTH);
    Poll();
    EXPECT_EQ(Backend->Opened,
              (std::vector<std::string>{"/dev/input/event4", "/dev/input/event2", "/dev/input/event3"}));
    const auto initial = System.BeginStep(Id);
    ASSERT_TRUE(initial);
    ASSERT_EQ(initial->RawEvents().size(), 1U);
    EXPECT_EQ(initial->RawEvents().front().DeviceId, kFirstSlot);
    ASSERT_TRUE(System.EndStep(Id));

    const auto& newcomer = AddDevice("new pad", "/dev/input/event6", "/sys/new");
    EnableButton(newcomer, BTN_SOUTH);
    auto& replacement = AddDevice("replacement pad", "/dev/input/event3", "/sys/replacement");
    EnableButton(replacement, BTN_SOUTH, true);
    EnableAxis(replacement, ABS_X, 7, 7, 7);
    EnableAxis(replacement, ABS_RY, -500, -10, 10);
    EnableAxis(replacement, ABS_Z, 10, 50, 10);
    Poll();
    const auto replaced = System.BeginStep(Id);
    ASSERT_TRUE(replaced);
    const auto events = replaced->RawEvents();
    ASSERT_EQ(events.size(), 3U);
    EXPECT_EQ(events.front().DeviceId, kFirstSlot);
    EXPECT_TRUE(std::holds_alternative<DeviceDisconnectedEvent>(events.front().Payload));
    const auto& reconnected = events.subspan(1).front();
    EXPECT_EQ(reconnected.DeviceId, kFirstSlot);
    EXPECT_EQ(std::get<DeviceConnectedEvent>(reconnected.Payload).Sample.Name, "replacement pad");
    EXPECT_EQ(events.back().DeviceId, kSecondSlot);
    EXPECT_EQ(replaced->PressCount(kInteract), 0U);
    ASSERT_TRUE(System.EndStep(Id));
    const auto snapshot = Source.Read(0);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(snapshot->LeftStick.X, 0);
    EXPECT_EQ(snapshot->RightStick.Y, 32767);
    EXPECT_EQ(snapshot->LeftTrigger, 0);

    Change(kRemove, "", "/sys/original");
    Replay(replacement, {Button(BTN_SOUTH, false), kReport, kDropped});
    replacement.Sync = {Button(BTN_SOUTH, true), kReport};
    Poll();
    const auto recovered = System.BeginStep(Id);
    ASSERT_TRUE(recovered);
    ASSERT_EQ(recovered->RawEvents().size(), 2U);
    EXPECT_TRUE(std::holds_alternative<DeviceConnectedEvent>(recovered->RawEvents().back().Payload));
    EXPECT_EQ(recovered->PressCount(kInteract), 0U);
    ASSERT_TRUE(System.EndStep(Id));

    Replay(replacement,
           {Button(BTN_SOUTH, false), kReport, Button(BTN_SOUTH, true), kReport, Button(BTN_SOUTH, false), kReport});
    Poll();
    const auto tap = System.BeginStep(Id);
    ASSERT_TRUE(tap);
    EXPECT_EQ(tap->RawEvents().size(), 3U);
    EXPECT_EQ(tap->PressCount(kInteract), 1U);
    EXPECT_FALSE(tap->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));

    replacement.ReadError = ENODEV;
    denied.OpenError = 0;
    EnableButton(denied, BTN_SOUTH);
    Change(kChange, "/dev/input/event2", "/sys/denied", true);
    Poll();
    const auto unplugged = System.BeginStep(Id);
    ASSERT_TRUE(unplugged);
    ASSERT_EQ(unplugged->RawEvents().size(), 2U);
    EXPECT_TRUE(std::holds_alternative<DeviceDisconnectedEvent>(unplugged->RawEvents().front().Payload));
    EXPECT_EQ(std::get<DeviceConnectedEvent>(unplugged->RawEvents().back().Payload).Sample.Name, "denied pad");
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(LinuxGamepad, ConnectionBacklog)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    auto& device = AddDevice("held pad", "/dev/input/event9", "/sys/held");
    EnableButton(device, BTN_SOUTH, true);
    // libevdev 的起始采样已经反映最终按住状态，fd 仍积压此前的释放和按下报告。
    Replay(device, {Button(BTN_SOUTH, false), kReport, Button(BTN_SOUTH, true), kReport});
    Poll();
    Poll();
    const auto initial = System.BeginStep(Id);
    ASSERT_TRUE(initial);
    EXPECT_EQ(initial->PressCount(kInteract), 0U);
    ASSERT_EQ(initial->RawEvents().size(), 1U);
    EXPECT_TRUE(std::holds_alternative<DeviceConnectedEvent>(initial->RawEvents().front().Payload));
    ASSERT_TRUE(System.EndStep(Id));

    Replay(device, {Button(BTN_SOUTH, false), kReport, Button(BTN_SOUTH, true), kReport});
    Poll();
    const auto active = System.BeginStep(Id);
    ASSERT_TRUE(active);
    EXPECT_EQ(active->PressCount(kInteract), 1U);
    EXPECT_TRUE(active->Held(kInteract));
    ASSERT_TRUE(System.EndStep(Id));
}

TEST_F(LinuxGamepad, ReusedPathBeforeNotification)
{
    Open({Bind(Describe(kInteract), DeviceKind::kGamepad, GamepadButton::kFaceSouth)});
    constexpr auto kPath = "/dev/input/event9";
    constexpr auto kOld = "/sys/original";
    constexpr auto kNew = "/sys/replacement";
    auto& original = AddDevice("original pad", kPath, kOld);
    original.OpenError = EACCES;
    Poll();
    ASSERT_EQ(Backend->Opened, (std::vector<std::string>{kPath}));

    const auto& replacement = Backend->Devices[kNew];
    libevdev_set_name(replacement.State.get(), "replacement pad");
    EnableButton(replacement, BTN_SOUTH, true);
    Backend->PathOwners.insert_or_assign(kPath, kNew);
    Change(kChange, kPath, kOld, true);
    Poll();
    const auto stale = System.BeginStep(Id);
    ASSERT_TRUE(stale);
    EXPECT_TRUE(stale->RawEvents().empty());
    EXPECT_EQ(Backend->Opened, (std::vector<std::string>{kPath, kPath}));
    ASSERT_TRUE(System.EndStep(Id));

    Change(kAdd, kPath, kNew, true);
    Poll();
    const auto discovered = System.BeginStep(Id);
    ASSERT_TRUE(discovered);
    const auto events = discovered->RawEvents();
    ASSERT_EQ(events.size(), 1U);
    EXPECT_EQ(events.front().DeviceId, kFirstSlot);
    EXPECT_EQ(std::get<DeviceConnectedEvent>(events.front().Payload).Sample.Name, "replacement pad");
    EXPECT_EQ(discovered->PressCount(kInteract), 0U);
    ASSERT_TRUE(System.EndStep(Id));
}
} // namespace
} // namespace pg::app::detail
