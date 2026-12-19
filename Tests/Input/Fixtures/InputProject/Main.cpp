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

#ifdef _WIN32
#include <windows.h> // IWYU pragma: keep

#include <errhandlingapi.h>
#include <filesystem>
#include <handleapi.h>
#include <minwindef.h>
#include <print>
#include <processthreadsapi.h>
#include <string>
#include <tlhelp32.h>
#include <winerror.h>
#endif

namespace
{
bool ReportLoadedImages()
{
#ifdef _WIN32
    auto* const images = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (images == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    const bool first = Module32FirstW(images, &entry) != FALSE;
    bool available = first;
    while (available)
    {
        const auto name = std::filesystem::path(entry.szModule).u8string();
        std::println("loaded {}", std::string(name.begin(), name.end()));
        available = Module32NextW(images, &entry) != FALSE;
    }
    const bool complete = first && GetLastError() == ERROR_NO_MORE_FILES;
    CloseHandle(images);
    return complete;
#else
    // Unix 验收脚本从系统加载器收集模块路径。
    return true;
#endif
}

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
    if (!modules || !std::ranges::any_of(
                        *modules, [](const auto& m)
                        { return m.Descriptor.Id == kInputModuleId && m.State == pg::module::ModuleState::kActive; }))
    {
        return false;
    }
    return ReportLoadedImages();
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
