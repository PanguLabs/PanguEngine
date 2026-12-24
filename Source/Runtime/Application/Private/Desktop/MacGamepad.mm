#include "MacGamepad.h"
#include "GamepadSource.h"
#include <Error.h>
#include <InputEvent.h>
#include <Result.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#include <chrono>
#include <cstdio>
#import <dispatch/dispatch.h>
#include <print>

namespace pg::app::detail
{
namespace
{
using input::GamepadButton;
using enum MacGamepadChangeKind;

struct ButtonControl
{
    GamepadButton Button{};
    GCControllerButtonInput* Input = nil;
};

auto Buttons(GCExtendedGamepad* profile)
{
    using enum GamepadButton;
    // GameController 的 A/B/X/Y 对应下、右、左、上四个物理位置。
    return std::array{
        ButtonControl{.Button = kFaceSouth, .Input = profile.buttonA},
        ButtonControl{.Button = kFaceEast, .Input = profile.buttonB},
        ButtonControl{.Button = kFaceWest, .Input = profile.buttonX},
        ButtonControl{.Button = kFaceNorth, .Input = profile.buttonY},
        ButtonControl{.Button = kLeftShoulder, .Input = profile.leftShoulder},
        ButtonControl{.Button = kRightShoulder, .Input = profile.rightShoulder},
        ButtonControl{.Button = kLeftStick, .Input = profile.leftThumbstickButton},
        ButtonControl{.Button = kRightStick, .Input = profile.rightThumbstickButton},
        ButtonControl{.Button = kDpadUp, .Input = profile.dpad.up},
        ButtonControl{.Button = kDpadDown, .Input = profile.dpad.down},
        ButtonControl{.Button = kDpadLeft, .Input = profile.dpad.left},
        ButtonControl{.Button = kDpadRight, .Input = profile.dpad.right},
        ButtonControl{.Button = kStart, .Input = profile.buttonMenu},
        ButtonControl{.Button = kBack, .Input = profile.buttonOptions},
        ButtonControl{.Button = kGuide, .Input = profile.buttonHome},
    };
}

std::uint16_t WithButton(std::uint16_t buttons, GamepadButton button, bool pressed)
{
    const auto mask = static_cast<unsigned>(GamepadButtonMask(button));
    return static_cast<std::uint16_t>(pressed ? buttons | mask : buttons & ~mask);
}

std::int16_t StickAxis(float value)
{
    constexpr float kPositiveRange = std::numeric_limits<std::int16_t>::max();
    constexpr float kNegativeRange = -static_cast<float>(std::numeric_limits<std::int16_t>::min());
    return static_cast<std::int16_t>(
        std::lround(std::clamp(value, -1.F, 1.F) * (value < 0.F ? kNegativeRange : kPositiveRange)));
}

std::uint8_t Trigger(float value)
{
    constexpr float kRange = std::numeric_limits<std::uint8_t>::max();
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.F, 1.F) * kRange));
}

PadStick ReadStick(GCControllerDirectionPad* stick)
{
    return {.X = StickAxis(stick.xAxis.value), .Y = StickAxis(stick.yAxis.value)};
}

PadSample Snapshot(GCController* controller, GCExtendedGamepad* profile)
{
    auto* const snapshot = [profile capture];
    std::uint16_t buttons{};
    for (const auto& [button, input] : Buttons(snapshot))
    {
        buttons = WithButton(buttons, button, input.pressed != NO);
    }
    const char* utf8Name = controller.vendorName.UTF8String;
    if (utf8Name == nullptr)
    {
        utf8Name = controller.productCategory.UTF8String;
    }
    return {
        .Connected = true,
        .Buttons = buttons,
        .LeftStick = ReadStick(snapshot.leftThumbstick),
        .RightStick = ReadStick(snapshot.rightThumbstick),
        .LeftTrigger = Trigger(snapshot.leftTrigger.value),
        .RightTrigger = Trigger(snapshot.rightTrigger.value),
        .Name = utf8Name != nullptr ? utf8Name : "Gamepad",
    };
}

class NativeGamepad final : public std::enable_shared_from_this<NativeGamepad>
{
public:
    NativeGamepad(GCController* controller, GCExtendedGamepad* profile, std::uint64_t device,
                  std::vector<MacGamepadChange>& changes)
        : Controller(controller)
        , Profile(profile)
        , Device(device)
        , Changes(changes)
    {
    }

    NativeGamepad(const NativeGamepad&) = delete;
    NativeGamepad& operator=(const NativeGamepad&) = delete;
    NativeGamepad(NativeGamepad&&) = delete;
    NativeGamepad& operator=(NativeGamepad&&) = delete;
    ~NativeGamepad()
    {
        for (const auto& control : Buttons(Profile))
        {
            control.Input.pressedChangedHandler = nil;
        }
        Profile.leftThumbstick.valueChangedHandler = nil;
        Profile.rightThumbstick.valueChangedHandler = nil;
        Profile.leftTrigger.valueChangedHandler = nil;
        Profile.rightTrigger.valueChangedHandler = nil;
    }

    void Listen()
    {
        const auto weak = weak_from_this();
        Controller.handlerQueue = dispatch_get_main_queue();
        for (const auto& control : Buttons(Profile))
        {
            const auto button = control.Button;
            control.Input.pressedChangedHandler = ^(GCControllerButtonInput* /*input*/, float /*value*/, BOOL pressed) {
              if (const auto gamepad = weak.lock())
              {
                  gamepad->Change(&PadSample::Buttons, WithButton(gamepad->Current.Buttons, button, pressed != NO));
              }
            };
        }
        BindStick(Profile.leftThumbstick, &PadSample::LeftStick);
        BindStick(Profile.rightThumbstick, &PadSample::RightStick);
        BindTrigger(Profile.leftTrigger, &PadSample::LeftTrigger);
        BindTrigger(Profile.rightTrigger, &PadSample::RightTrigger);

        Current = Snapshot(Controller, Profile);
        Changes.push_back({.Device = Device, .Kind = kConnect, .Sample = Current});
    }

    [[nodiscard]] bool Matches(GCController* controller) const { return Controller == controller; }
    [[nodiscard]] std::uint64_t Id() const { return Device; }

private:
    void BindStick(GCControllerDirectionPad* input, PadStick PadSample::* member)
    {
        const auto weak = weak_from_this();
        input.valueChangedHandler = ^(GCControllerDirectionPad* /*input*/, float x, float y) {
          if (const auto gamepad = weak.lock())
          {
              gamepad->Change(member, PadStick{.X = StickAxis(x), .Y = StickAxis(y)});
          }
        };
    }

    void BindTrigger(GCControllerButtonInput* input, std::uint8_t PadSample::* member)
    {
        const auto weak = weak_from_this();
        input.valueChangedHandler = ^(GCControllerButtonInput* /*input*/, float value, BOOL /*pressed*/) {
          if (const auto gamepad = weak.lock())
          {
              gamepad->Change(member, Trigger(value));
          }
        };
    }

    template <class T>
    void Change(T PadSample::* member, T value)
    {
        // 使用该回调的值，以免较新的状态覆盖尚未消费的按下或释放。
        auto& current = Current.*member;
        if (current != value)
        {
            current = value;
            Changes.push_back({.Device = Device, .Kind = kInput, .Sample = Current});
        }
    }

    GCController* Controller;
    GCExtendedGamepad* Profile;
    std::uint64_t Device;
    std::vector<MacGamepadChange>& Changes;
    PadSample Current;
};

class NativeGamepads
{
public:
    void Connect(GCController* controller)
    {
        auto* const profile = controller.extendedGamepad;
        if (profile == nil || Find(controller) != Controllers.end())
        {
            return;
        }
        const auto& gamepad =
            Controllers.emplace_back(std::make_shared<NativeGamepad>(controller, profile, ++NextDevice, Changes));
        gamepad->Listen();
    }

    void Disconnect(GCController* controller)
    {
        const auto gamepad = Find(controller);
        if (gamepad != Controllers.end())
        {
            Changes.push_back({.Device = (*gamepad)->Id(), .Kind = kDisconnect, .Sample = {}});
            Controllers.erase(gamepad);
        }
    }

    [[nodiscard]] std::vector<MacGamepadChange> Drain() { return std::exchange(Changes, {}); }

private:
    std::vector<std::shared_ptr<NativeGamepad>>::iterator Find(GCController* controller)
    {
        return std::ranges::find_if(Controllers, [controller](const auto& pad) { return pad->Matches(controller); });
    }

    std::vector<MacGamepadChange> Changes;
    std::vector<std::shared_ptr<NativeGamepad>> Controllers;
    std::uint64_t NextDevice{};
};

class GameControllerBackend final : public MacGamepadBackend
{
public:
    GameControllerBackend() = default;
    GameControllerBackend(const GameControllerBackend&) = delete;
    GameControllerBackend& operator=(const GameControllerBackend&) = delete;
    GameControllerBackend(GameControllerBackend&&) = delete;
    GameControllerBackend& operator=(GameControllerBackend&&) = delete;
    ~GameControllerBackend() override
    {
        if (ConnectObserver != nil)
        {
            auto* const center = NSNotificationCenter.defaultCenter;
            [center removeObserver:ConnectObserver];
            [center removeObserver:DisconnectObserver];
        }
    }

    [[nodiscard]] std::vector<MacGamepadChange> Drain() override
    {
        @autoreleasepool
        {
            if (ConnectObserver == nil)
            {
                Start();
            }
            return Gamepads->Drain();
        }
    }

private:
    void Start()
    {
        const std::weak_ptr<NativeGamepads> weak = Gamepads;
        auto* const center = NSNotificationCenter.defaultCenter;
        auto* const queue = NSOperationQueue.mainQueue;
        ConnectObserver = [center addObserverForName:GCControllerDidConnectNotification
                                              object:nil
                                               queue:queue
                                          usingBlock:^(NSNotification* notification) {
                                            if (const auto gamepads = weak.lock())
                                            {
                                                gamepads->Connect(notification.object);
                                            }
                                          }];
        DisconnectObserver = [center addObserverForName:GCControllerDidDisconnectNotification
                                                 object:nil
                                                  queue:queue
                                             usingBlock:^(NSNotification* notification) {
                                               if (const auto gamepads = weak.lock())
                                               {
                                                   gamepads->Disconnect(notification.object);
                                               }
                                             }];
        for (GCController* controller in GCController.controllers)
        {
            Gamepads->Connect(controller);
        }
    }

    std::shared_ptr<NativeGamepads> Gamepads = std::make_shared<NativeGamepads>();
    id ConnectObserver = nil;
    id DisconnectObserver = nil;
};
} // namespace

struct MacGamepadSource::Impl
{
    struct Device
    {
        std::uint64_t Id;
        PadSample Current;
        std::optional<std::uint32_t> Slot;
    };

    [[nodiscard]] auto FindSlot(std::uint32_t slot) const
    {
        return std::ranges::find_if(Devices, [slot](const Device& device) { return device.Slot == slot; });
    }

    void AssignSlot(std::uint32_t slot, std::vector<PadReport>& reports)
    {
        // 槽位空出时，等待中的设备以当前状态作为连接基线。
        const auto waiting = std::ranges::find_if(Devices, [](const Device& device) { return !device.Slot; });
        if (waiting != Devices.end())
        {
            waiting->Slot = slot;
            reports.push_back({.Slot = slot, .Sample = waiting->Current, .Baseline = true});
        }
    }

    void Apply(MacGamepadChange& change, std::vector<PadReport>& reports)
    {
        const auto device = std::ranges::find(Devices, change.Device, &Device::Id);
        if (change.Kind == kConnect)
        {
            if (!change.Sample.Connected || device != Devices.end())
            {
                return;
            }
            Devices.push_back({.Id = change.Device, .Current = std::move(change.Sample), .Slot = {}});
            for (std::uint32_t slot = 0; slot < kGamepadSlotCount; ++slot)
            {
                if (FindSlot(slot) == Devices.end())
                {
                    AssignSlot(slot, reports);
                    break;
                }
            }
            return;
        }
        if (device == Devices.end())
        {
            return;
        }
        const auto slot = device->Slot;
        if (change.Kind == kDisconnect)
        {
            Devices.erase(device);
            if (slot)
            {
                reports.push_back({.Slot = *slot, .Sample = {}});
                AssignSlot(*slot, reports);
            }
        }
        else if (change.Sample != device->Current)
        {
            device->Current = std::move(change.Sample);
            if (slot)
            {
                reports.push_back({.Slot = *slot, .Sample = device->Current});
            }
        }
    }

    std::unique_ptr<MacGamepadBackend> Backend;
    std::vector<Device> Devices;
};

MacGamepadSource::MacGamepadSource()
    : MacGamepadSource(std::make_unique<GameControllerBackend>())
{
}
MacGamepadSource::MacGamepadSource(std::unique_ptr<MacGamepadBackend> backend)
    : State(std::make_unique<Impl>(Impl{.Backend = std::move(backend), .Devices = {}}))
{
}
MacGamepadSource::~MacGamepadSource() = default;

Result<PadSample> MacGamepadSource::Read(std::uint32_t slot)
{
    if (slot >= kGamepadSlotCount)
    {
        constexpr auto kGamepadDomain = ErrorDomainId::Constant<0x70672e706164ULL>();
        return std::unexpected(Error{kGamepadDomain, EINVAL});
    }
    const auto device = State->FindSlot(slot);
    return device == State->Devices.end() ? PadSample{} : device->Current;
}

Result<std::vector<PadReport>> MacGamepadSource::ReadBatch()
{
    static const bool kTrace = NSProcessInfo.processInfo.environment[@"PANGU_TRACE_MAC_GAMEPAD"] != nil;
    static constexpr std::array kKinds{"connect", "input", "disconnect"};
    std::vector<PadReport> reports;
    auto changes = State->Backend->Drain();
    reports.reserve(changes.size());
    for (auto& change : changes)
    {
        if (kTrace)
        {
            const auto& sample = change.Sample;
            const auto time = std::chrono::steady_clock::now().time_since_epoch();
            std::println("mac-gamepad-raw kind={} face-south={} device={} t-us={} left=({}, {}) right=({}, {}) "
                         "triggers=({}, {}) buttons={:#x} name={}",
                         kKinds.at(static_cast<std::size_t>(change.Kind)),
                         (sample.Buttons & GamepadButtonMask(GamepadButton::kFaceSouth)) != 0 ? 1 : 0, change.Device,
                         std::chrono::duration_cast<std::chrono::microseconds>(time).count(), sample.LeftStick.X,
                         sample.LeftStick.Y, sample.RightStick.X, sample.RightStick.Y, sample.LeftTrigger,
                         sample.RightTrigger, sample.Buttons, sample.Name);
            std::fflush(stdout);
        }
        State->Apply(change, reports);
    }
    return reports;
}
} // namespace pg::app::detail
