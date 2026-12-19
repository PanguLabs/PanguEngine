#pragma once

#include <ModuleDeclaration.h>
#include <PanguECSExport.h>
#include <Result.h>
#include <SceneGraph.h>
#include <ScopeIdentity.h>
#include <cstddef>
#include <expected>
#include <flecs.h>
#include <memory>
#include <type_traits>

namespace pg::ecs
{
namespace detail
{
class WorldFactory;
} // namespace detail

inline constexpr module::DeclarationId kEcsWorldDeclaration{
    .Bytes =
        {
            std::byte{0x06},
            std::byte{0x89},
            std::byte{0x55},
            std::byte{0x5c},
            std::byte{0x44},
            std::byte{0x23},
            std::byte{0x4a},
            std::byte{0x7c},
            std::byte{0x95},
            std::byte{0x28},
            std::byte{0x48},
            std::byte{0xf1},
            std::byte{0x4d},
            std::byte{0xd4},
            std::byte{0x1e},
            std::byte{0xba},
        },
};

// 在主线程使用，原生访问及 Query 生命周期受同一个 World Borrow 保护。
class PG_ECS_API World final
{
public:
    ~World() noexcept;
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    // 先释放原生 Query 和其他临时对象，再释放 Borrow。原生 World 仍由 Scope 拥有。
    [[nodiscard]] flecs::world& Native() noexcept;
    [[nodiscard]] scene::SceneGraph& Scenes() noexcept;
    // 在原生遍历外推进，在系统结束后处理场景请求。成功返回 false 表示收到 quit。
    // 推进和回调期间禁止重入 Scope 或 Host 关闭。
    [[nodiscard]] Result<bool> Progress(double deltaSeconds) noexcept;
    // 通过全部前置检查后、执行系统前，同步准备此步。准备失败会取消推进。
    template <class Prepare>
        requires std::is_nothrow_invocable_r_v<Status, const Prepare&>
    [[nodiscard]] Result<bool> Progress(double deltaSeconds, const Prepare& prepare) noexcept
    {
        const auto delta = BeginProgress(deltaSeconds);
        if (!delta)
        {
            return std::unexpected(delta.error());
        }
        return FinishProgress(*delta, prepare());
    }

private:
    friend class detail::WorldFactory;
    explicit World(module::ScopeHandle scope) noexcept;
    [[nodiscard]] Result<ecs_ftime_t> BeginProgress(double deltaSeconds) noexcept;
    [[nodiscard]] Result<bool> FinishProgress(ecs_ftime_t delta, Status prepared) noexcept;
    void SetAdmission(module::ScopeAdmission admission) noexcept;
    void RequestStop() noexcept;
    // 原生 World 及其组件 hook 清理完成后才释放 provider 代码。
    std::unique_ptr<scene::detail::SceneComponentRegistry> SceneComponents;
    flecs::world NativeWorld;
    scene::SceneGraph Scene;
};
} // namespace pg::ecs
