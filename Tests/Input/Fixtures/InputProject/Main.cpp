#include "Actions.h"
#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputAction.h>
#include <InputEvent.h>
#include <InputMapping.h>
#include <InputModule.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <ModuleManager.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <span>

namespace
{
bool Run(pg::engine::EngineHost const& host)
{
    using namespace pg::input;
    InputSystem system;
    const MappingContext mapping{
        .Id = {{1}},
        .Bindings =
            {
                {
                    .Action = Describe(input_project::kInteract),
                    .Device = DeviceKind::kKeyboard,
                    .Control = PhysicalKey::kE,
                },
            },
    };
    const MappingActivation initial{.Id = mapping.Id, .Priority = 0};
    auto session = OpenSession(host, system, std::span{&mapping, 1U}, std::span{&initial, 1U});
    if (!session)
    {
        return false;
    }
    const auto id = session->Context();
    if (!system.SetFocus(id) || !system.Submit(
                                    {
                                        .Timestamp = {},
                                        .DeviceId = 1,
                                        .WindowId = {},
                                        .Payload = KeyEvent{.Physical = PhysicalKey::kE, .Logical = {}, .Down = true},
                                    },
                                    id))
    {
        return false;
    }
    auto step = system.BeginStep(id);
    if (!step || step->PressCount(input_project::kInteract) != 1 || !step->Held(input_project::kInteract) ||
        step->RawEvents().size() != 1 || !system.EndStep(id))
    {
        return false;
    }
    const auto modules = host.InspectModules();
    return modules && std::ranges::any_of(
                          *modules, [](const auto& m)
                          { return m.Descriptor.Id == kInputModuleId && m.State == pg::module::ModuleState::kActive; });
}
} // namespace

int main()
{
    const std::array<pg::module::QueryModuleFn, 2> queries{pg::input::QueryInputModule, input_project::QueryGame};
    pg::engine::EngineHost host;
    pg::engine::HostStartupConfig config{};
    config.Logging.Enabled = pg::log::OutputMask::kNone;
    config.Logging.Required = pg::log::OutputMask::kNone;
    config.AdditionalResidentQueries = queries;
    pg::engine::HostOperationReport report;
    if (!host.Start(config, report))
    {
        return EXIT_FAILURE;
    }
    const bool passed = Run(host);
    if (!host.BeginShutdown(report) || !host.TryFinishShutdown(report) || !passed)
    {
        return EXIT_FAILURE;
    }
    std::puts("input-session-closed");
    return EXIT_SUCCESS;
}
