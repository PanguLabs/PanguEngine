#pragma once

#include <InputContext.h>
#include <PanguApplicationExport.h>
#include <Result.h>
#include <cstdint>
#include <optional>
#include <span>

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
enum class Key : std::uint8_t
{
    kE,
    kMouseLeft,
    kMouseRight,
    kMouseMiddle,
    kMouseX1,
    kMouseX2,
};

struct KeyTransition
{
    app::Key Key{};
    bool Pressed{};
};

struct SimulationInput
{
    double DeltaSeconds{};
    std::span<const KeyTransition> Keys;
    std::optional<input::StepView> Actions;
};

// 输入只在当前 World 的 Progress 期间有效，按宿主接收顺序保留。
[[nodiscard]] PG_APPLICATION_API std::optional<SimulationInput> ReadSimulationInput(ecs::World& world) noexcept;
// 成功表示已入队。模拟步在 Progress 返回后处理实际写入。
[[nodiscard]] PG_APPLICATION_API Status QueueLocalTransform(ecs::World& world, scene::EntityRef target,
                                                            const scene::AffineTransform& pose) noexcept;
// 主线程在绘制前调用一次。返回 false 表示 World 已请求退出。
[[nodiscard]] PG_APPLICATION_API Result<bool> AdvanceSimulation(ecs::World& world, double deltaSeconds,
                                                                std::span<const KeyTransition> keys) noexcept;
// 此入口负责指定上下文的 BeginStep 和 EndStep。系统在 Progress 期间可重复读取 Actions。
[[nodiscard]] PG_APPLICATION_API Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds,
                                                                     input::InputSystem& system,
                                                                     input::ContextId id) noexcept;
} // namespace pg::app
