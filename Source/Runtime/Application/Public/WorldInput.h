#pragma once

#include <InputContext.h>
#include <PanguApplicationExport.h>
#include <Result.h>
#include <WindowRequests.h>
#include <optional>

namespace pg::ecs
{
class World;
}

namespace pg::input
{
class InputSystem;
}

namespace pg::scene
{
struct AffineTransform;
struct EntityRef;
} // namespace pg::scene

namespace pg::app
{
struct SimulationInput
{
    double DeltaSeconds{};
    std::optional<input::StepView> Actions;
    // 只有请求端点可以复制到工作线程并在 Progress 返回后使用。
    WindowRequests Requests{};
};

// 输入只在当前 World 的 Progress 期间有效，按宿主接收顺序保留。
[[nodiscard]] PG_APPLICATION_API std::optional<SimulationInput> ReadSimulationInput(ecs::World& world) noexcept;
// 成功表示已入队。模拟步在 Progress 返回后处理实际写入。
[[nodiscard]] PG_APPLICATION_API Status QueueLocalTransform(ecs::World& world, scene::EntityRef target,
                                                            const scene::AffineTransform& pose) noexcept;
// 主线程在绘制前调用一次，由此入口打开和结束输入步。系统可在 Progress 期间重复读取 Actions。
// 返回 false 表示 World 已请求退出。
[[nodiscard]] PG_APPLICATION_API Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds,
                                                                     input::InputSystem& system,
                                                                     input::ContextId id) noexcept;
[[nodiscard]] PG_APPLICATION_API Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds,
                                                                     input::InputSystem& system, input::ContextId id,
                                                                     WindowRequests requests) noexcept;
} // namespace pg::app
