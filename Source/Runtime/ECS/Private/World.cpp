#include <World.h>

#include "SceneGraphState.h"

#include <EcsError.h>
#include <Result.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <cmath>
#include <expected>
#include <flecs.h>
#include <limits>
#include <memory>
#include <utility>

namespace pg::ecs
{
World::World(module::ScopeHandle scope) noexcept
    : SceneComponents(std::make_unique<scene::detail::SceneComponentRegistry>())
    , Scene(scope, NativeWorld, *SceneComponents)
{
}
World::~World() noexcept = default;

// NOLINTNEXTLINE(misc-include-cleaner) 上游公共头 flecs.h 提供 world，但未标注其重导出关系。
flecs::world& World::Native() noexcept { return NativeWorld; }
scene::SceneGraph& World::Scenes() noexcept { return Scene; }

void World::SetAdmission(module::ScopeAdmission admission) noexcept { Scene.SetAdmission(std::move(admission)); }
void World::RequestStop() noexcept { Scene.Retire(); }

Result<bool> World::Progress(double deltaSeconds) noexcept
{
    return Progress(deltaSeconds, [] noexcept -> Status { return {}; });
}

Result<ecs_ftime_t> World::BeginProgress(double deltaSeconds) noexcept
{
    if (const auto admission = Scene.CheckAdmission(); !admission)
    {
        return std::unexpected(admission.error());
    }
    if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0 || deltaSeconds > std::numeric_limits<ecs_ftime_t>::max())
    {
        return std::unexpected(MakeEcsError(EcsError::kInvalidDeltaTime));
    }

    const auto delta = static_cast<ecs_ftime_t>(deltaSeconds);
    // 转换后为零会让 flecs 改用自动采样时钟。
    if (!std::isfinite(delta) || delta <= ecs_ftime_t{0})
    {
        return std::unexpected(MakeEcsError(EcsError::kInvalidDeltaTime));
    }
    if (const auto safe = Scene.CheckSafePoint(); !safe)
    {
        return std::unexpected(safe.error());
    }
    Scene.Progressing = true;
    return delta;
}

Result<bool> World::FinishProgress(ecs_ftime_t delta, Status prepared) noexcept
{
    if (!prepared)
    {
        Scene.Progressing = false;
        return std::unexpected(prepared.error());
    }
    const bool running = NativeWorld.progress(delta);
    Scene.Progressing = false;
    // 即使系统调用 quit，本轮 flecs 遍历已经结束，仍需处理安全点。
    if (Scene.CheckSafePoint())
    {
        Scene.FlushPending();
    }
    return running;
}
} // namespace pg::ecs
