#pragma once

#include <ModuleDeclaration.h>
#include <PanguApplication.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldRenderScene.h>

#include <cstddef>

// NOLINTNEXTLINE(readability-identifier-naming) -- 模块命名空间须与清单名称一致。
namespace pg::project::OriginGame
{
inline constexpr module::DeclarationId kBridgeDeclaration{.Bytes = {std::byte{0xa6}, std::byte{0x70}, std::byte{0x68}}};

class RetainedScene final
{
public:
    RetainedScene() noexcept;
    [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle scope) noexcept;
    [[nodiscard]] static const renderer::IndexedQuad* GetQuad() noexcept;
    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept;

private:
    [[nodiscard]] bool Signal(const char* name) const noexcept;
    [[nodiscard]] bool StopRequested() const noexcept;
    [[nodiscard]] Status Initialize(app::GraphicsContext& graphics, flecs::world& world,
                                    app::WorldRenderScene& bridge) noexcept;
    const engine::EngineHost* Host{};
    module::ScopeAccess<ecs::World> WorldAccess;
    module::ScopeAccess<app::WorldRenderScene> BridgeAccess;
    renderer::SceneId Scene{};
    renderer::SceneId Empty{};
    renderer::SceneId Direct{};
    renderer::MeshId Panel{};
    renderer::MaterialId Brick{};
    renderer::MaterialId Tile{};
    flecs::entity_t FrontEntity{};
    renderer::InstanceDesc Front{};
    unsigned Requests{};
    unsigned Skipped{};
    bool Observing{};
    bool Reverse{};
    bool Initialized{};
    bool Reopened{};
    bool Moved{};
    bool Small{};
    bool TailAdded{};
};
} // namespace pg::project::OriginGame
