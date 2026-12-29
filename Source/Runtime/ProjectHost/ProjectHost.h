#pragma once

#ifdef PG_PROJECT_STAGE_STARTUP
#include <AssetModule.h>
#include <TaskModule.h>
#include <array>
#include <cstddef>
#endif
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

namespace pg::project
{
#ifdef PG_PROJECT_STAGE_STARTUP
// 只有选择 Stage 的 Game 才向 Host 加入这两个常驻模块。
template <std::size_t Size>
[[nodiscard]] constexpr auto StageQueries(const std::array<module::QueryModuleFn, Size>& queries)
{
    std::array<module::QueryModuleFn, Size + 2> result{task::QueryTaskModule, asset::QueryAssetModule};
    for (std::size_t i = 0; i < Size; ++i)
    {
        result.at(i + 2) = queries.at(i);
    }
    return result;
}
#endif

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
    // run 在自身作用域内先释放消费者和 StageSession，资产 Busy 时由会话继续泵清理。
    const Status project = run(host);
    const auto shutdown = CloseProjectHost(host);
    return {
        .Stage = shutdown ? ProjectHostStage::kClosed : ProjectHostStage::kShutdownFailed,
        .Outcome = project ? shutdown : project,
    };
}
} // namespace pg::project
