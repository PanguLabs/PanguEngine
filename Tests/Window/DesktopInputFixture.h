#pragma once

#include "../Input/InputFixture.h"
#include "DesktopInput.h"
#include "GameInput.h"
#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputMapping.h"
#include "LogTypes.h"
#include "ModuleDescriptor.h"
#include "Result.h"
#include "Window.h"
#include "WindowController.h"
#include "WindowRequests.h"
#include "WindowTypes.h"
#include <ActionSet.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputAssets.h>
#include <InputModule.h>
#include <PanguApplication.h>
#include <RegistrationContext.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

namespace pg::input::test
{
using app::detail::PauseReason;
inline constexpr Action<bool, Behavior::kState> kPointer{"game.pointer"};
inline const module::ModuleDefinition* QueryDesktopGame() noexcept
{
    static constexpr std::array kDependencies{module::ModuleDependency{.Id = kInputModuleId, .Version = {.Major = 1}}};
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xab}}},
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "DesktopInput",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> Status
        {
            const std::array actions{Describe(kInteract), Describe(kLook), Describe(kPointer)};
            return DeclareActionSet(registration, {.Bytes = {std::byte{1}}}, actions);
        },
    };
    return &kDefinition;
}
class Driver final : public app::detail::WindowDriver
{
public:
    Status Apply(std::uint64_t /*token*/, const window::Control& control) override
    {
        if (const auto* capture = std::get_if<window::Capture>(&control))
        {
            Actual.Captured = capture->Enabled;
        }
        return {};
    }
    [[nodiscard]] window::Metrics Current() const noexcept override { return Actual; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {.Capture = true}; }
    [[nodiscard]] bool HostOwnsCapture() const noexcept override { return EditorDragging; }
    bool EditorDragging{};
    window::Metrics Actual{.Id = 1, .Focused = true};
};
struct DesktopInput : ::testing::Test
{
    engine::EngineHost Host;
    Driver Native;
    app::detail::DesktopInput Desktop;
    app::detail::GameInput Game;
    ContextId Id{};
    ContextId Editor{};

protected:
    void SetUp() override
    {
        const std::array<module::QueryModuleFn, 2> residents{QueryInputModule, QueryDesktopGame};
        engine::HostStartupConfig config{};
        config.Logging.Enabled = log::OutputMask::kNone;
        config.Logging.Required = log::OutputMask::kNone;
        config.AdditionalResidentQueries = residents;
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.Start(config, report));
        const auto editor = Desktop.OpenEditor(Native.Actual.Id);
        ASSERT_TRUE(editor);
        Editor = *editor;
        const MappingContext mapping{
            .Id = {.Bytes = {1}},
            .Bindings =
                {
                    Bind(Describe(kInteract), DeviceKind::kKeyboard, PhysicalKey::kE),
                    Bind(Describe(kPointer), DeviceKind::kMouse, MouseButton::kLeft),
                    Bind(Describe(kLook), DeviceKind::kMouse, MouseAxis::kMotion),
                },
        };
        const MappingBundle bundle{.Mappings = {mapping}, .InitialMappings = {{.Id = mapping.Id}}};
        ASSERT_TRUE(Game.Start(Host, Desktop.System(), bundle, true));
        Id = Game.Context();
        ASSERT_TRUE(Desktop.Attach(Game, Native));
        ASSERT_TRUE(Desktop.Focus(Id));
    }
    void Send(EventPayload payload, DeviceId device = 1)
    {
        ASSERT_TRUE(Desktop.Dispatch(
            Event{.Timestamp = {}, .DeviceId = device, .WindowId = 1, .Payload = std::move(payload)}, Id));
    }
    void Window(window::EventKind kind)
    {
        ASSERT_TRUE(Desktop.Dispatch(
            window::WindowEvent{.NativeGeneration = 1, .Actual = Native.Actual, .Kind = kind, .Timestamp = {}}, Id));
    }
};
} // namespace pg::input::test
