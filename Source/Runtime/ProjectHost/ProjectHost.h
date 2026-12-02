#pragma once

#include <EngineHost.h>
#include <HostError.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <ModuleManager.h>
#include <Result.h>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>

namespace pg::project
{
enum class ProjectHostStage : std::uint8_t
{
    kStartupFailed,
    kShutdownFailed,
    kClosed,
};

struct ProjectHostResult
{
    ProjectHostStage Stage;
    Status Outcome;
};

[[nodiscard]] inline Status StartProjectHost(engine::EngineHost& host,
                                             std::span<const module::ModuleLoadCandidate> modules,
                                             std::span<const module::QueryModuleFn> residentQueries)
{
    engine::HostOperationReport report;
    const engine::HostStartupConfig config{
        .AdditionalResidentQueries = residentQueries,
        .ResidentBindings = {},
        .Modules = modules,
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    return host.Start(config, report);
}

[[nodiscard]] inline Status CloseProjectHost(engine::EngineHost& host)
{
    engine::HostOperationReport report;
    const auto closing = host.BeginShutdown(report);
    const auto closed = host.TryFinishShutdown(report);
    auto shutdown = closing ? closed : closing;
    if (shutdown && host.GetState() != engine::HostState::kClosed)
    {
        shutdown = std::unexpected(engine::MakeHostError(engine::HostError::kBusy));
    }
    return shutdown;
}

[[nodiscard]] ProjectHostResult RunProjectHost(std::span<const module::ModuleLoadCandidate> modules,
                                               std::span<const module::QueryModuleFn> residentQueries, const auto& run)
{
    engine::EngineHost host;
    if (const auto started = StartProjectHost(host, modules, residentQueries); !started)
    {
        return {.Stage = ProjectHostStage::kStartupFailed, .Outcome = started};
    }
    const Status project = run(std::as_const(host));
    const auto shutdown = CloseProjectHost(host);
    return {
        .Stage = shutdown ? ProjectHostStage::kClosed : ProjectHostStage::kShutdownFailed,
        .Outcome = project ? shutdown : project,
    };
}
} // namespace pg::project
