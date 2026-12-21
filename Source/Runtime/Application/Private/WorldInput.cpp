#include <WorldInput.h>

#include <EcsError.h>
#include <InputContext.h>
#include <InputSystem.h>
#include <Result.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <World.h>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

namespace pg::app
{
namespace
{
struct LocalTransformWrite
{
    scene::EntityRef Target;
    scene::AffineTransform Pose;
};

struct SimulationStep
{
    std::optional<SimulationInput> Input;
    std::vector<LocalTransformWrite> Writes;
};

// 单例只在本 World 的同步步内借用调用方栈上的状态。
struct SimulationSlot
{
    SimulationStep* Step{};
};

constexpr const char* kSimulationSlotName = "::PanguSimulationSlot";

[[nodiscard]] SimulationStep* CurrentStep(ecs::World& world) noexcept
{
    const auto slotEntity = world.Native().lookup(kSimulationSlotName);
    const auto* slot = slotEntity ? slotEntity.try_get<SimulationSlot>() : nullptr;
    return slot != nullptr ? slot->Step : nullptr;
}
} // namespace

std::optional<SimulationInput> ReadSimulationInput(ecs::World& world) noexcept
{
    const auto* step = CurrentStep(world);
    return step != nullptr ? step->Input : std::nullopt;
}

Status QueueLocalTransform(ecs::World& world, scene::EntityRef target, const scene::AffineTransform& pose) noexcept
{
    auto* step = CurrentStep(world);
    if (step == nullptr || !step->Input)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kUnsafeScenePoint));
    }
    if (const auto targetEntity = world.Scenes().Resolve(target); !targetEntity)
    {
        return std::unexpected(targetEntity.error());
    }
    step->Writes.push_back({.Target = target, .Pose = pose});
    return {};
}

Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds, input::InputSystem& system,
                                    input::ContextId id) noexcept
{
    return AdvanceInputSimulation(world, deltaSeconds, system, id, {});
}

Result<bool> AdvanceInputSimulation(ecs::World& world, double deltaSeconds, input::InputSystem& system,
                                    input::ContextId id, WindowRequests requests) noexcept
{
    const auto& native = world.Native();
    if (CurrentStep(world) != nullptr)
    {
        return std::unexpected(ecs::MakeEcsError(ecs::EcsError::kUnsafeScenePoint));
    }
    SimulationStep step;
    auto slotEntity = native.lookup(kSimulationSlotName);
    const auto prepare = [&] noexcept -> Status
    {
        const auto view = system.BeginStep(id);
        if (!view)
        {
            return std::unexpected(view.error());
        }
        if (!slotEntity)
        {
            slotEntity = native.component<SimulationSlot>(kSimulationSlotName);
            slotEntity.set(SimulationSlot{});
        }
        step.Input.emplace(
            SimulationInput{.DeltaSeconds = deltaSeconds, .Actions = *view, .Requests = std::move(requests)});
        slotEntity.get_mut<SimulationSlot>().Step = &step;
        return {};
    };
    const auto running = world.Progress(deltaSeconds, prepare);
    if (!step.Input)
    {
        return running;
    }
    step.Input.reset();
    const auto applied = running.and_then(
        [&](bool keepRunning) noexcept -> Result<bool>
        {
            auto& graph = world.Scenes();
            for (const auto& write : step.Writes)
            {
                const auto written = graph.SetLocalTransform(write.Target, write.Pose);
                // Progress 的安全点可能已卸载原实例，继续处理其余有效写入。
                if (!written && written.error() != ecs::MakeEcsError(ecs::EcsError::kInvalidEntityRef))
                {
                    return std::unexpected(written.error());
                }
            }
            return keepRunning;
        });
    // Progress 和写入回调都可能让实体迁表，不能跨安全点保存组件引用。
    if (slotEntity.is_alive())
    {
        if (auto* slot = slotEntity.try_get_mut<SimulationSlot>())
        {
            slot->Step = nullptr;
        }
    }
    if (const auto ended = system.EndStep(id); !ended && applied)
    {
        return std::unexpected(ended.error());
    }
    return applied;
}
} // namespace pg::app
