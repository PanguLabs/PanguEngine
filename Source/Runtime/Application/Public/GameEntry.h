#pragma once

#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <PanguApplication.h> // IWYU pragma: export
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <WorldInput.h>

#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace pg::scene
{
struct SceneRecipe;
}

namespace pg::app
{

inline constexpr module::DeclarationId kGameEntryDeclaration{
    .Bytes =
        {
            std::byte{0x8a},
            std::byte{0xbb},
            std::byte{0x39},
            std::byte{0xf2},
            std::byte{0x1d},
            std::byte{0x31},
            std::byte{0x44},
            std::byte{0xfb},
            std::byte{0x9e},
            std::byte{0xfa},
            std::byte{0xbb},
            std::byte{0x0c},
            std::byte{0x84},
            std::byte{0x8a},
            std::byte{0x55},
            std::byte{0x26},
        },
};

// 模块工厂在 Host 作用域登记此类型，业务实例随资源销毁。
class PG_APPLICATION_API GameEntry final
{
public:
    template <class Game>
        requires requires(Game& game, GraphicsContext& graphics, std::string_view text) {
            { game.Start(text, text) } noexcept -> std::same_as<Status>;
            { game.Frame(graphics) } noexcept -> std::same_as<Result<LoopControl>>;
            { game.Stop() } noexcept -> std::same_as<void>;
        }
    // game 必须非空，项目可选地提供 GetQuad() const noexcept，返回会话期间有效的几何数据。
    explicit GameEntry(std::unique_ptr<Game> game)
        : Implementation(std::make_unique<Model<Game>>(std::move(game)))
    {
    }
    GameEntry(const GameEntry&) = delete;
    GameEntry& operator=(const GameEntry&) = delete;
    GameEntry(GameEntry&&) = delete;
    GameEntry& operator=(GameEntry&&) = delete;
    ~GameEntry();

    // project 和 scene 仅在本次调用期间有效，均使用 UTF-8。
    [[nodiscard]] Status Start(std::string_view project, std::string_view scene) noexcept;
    // Game 可实现 BindWorld。宿主须在借用期内调用 FinishWorld 退休该 World。
    // 可选的 UsesWorld() const noexcept 在 Start 完成后决定是否创建 World。
    [[nodiscard]] Status StartWorld(engine::EngineHost& host) noexcept;
    // 显式 Recipe 总是创建 World。在 BindWorld 完成后加载，失败也由 FinishWorld 统一清理。
    [[nodiscard]] Status StartWorld(engine::EngineHost& host, const scene::SceneRecipe& recipe) noexcept;
    // 正式项目入口在 World 开放后调用 owner 声明的场景准备器，再加载文档。
    [[nodiscard]] Status StartWorld(engine::EngineHost& host, module::ModuleId owner,
                                    const scene::SceneRecipe* recipe) noexcept;
    [[nodiscard]] Status FinishWorld() noexcept;
    // 只推进已加载文档的 World。手工绑定的 World 仍由项目负责。
    [[nodiscard]] Result<bool> AdvanceInput(double deltaSeconds, input::InputSystem& system, input::ContextId id,
                                            WindowRequests requests) noexcept;
    [[nodiscard]] Result<LoopControl> Frame(GraphicsContext& graphics) noexcept;
    void Stop() noexcept;
    [[nodiscard]] const renderer::IndexedQuad* GetQuad() const noexcept;

private:
    struct Callable
    {
        Callable() = default;
        Callable(const Callable&) = delete;
        Callable& operator=(const Callable&) = delete;
        Callable(Callable&&) = delete;
        Callable& operator=(Callable&&) = delete;
        virtual ~Callable() = default;
        [[nodiscard]] virtual Status Start(std::string_view project, std::string_view scene) noexcept = 0;
        [[nodiscard]] virtual Result<LoopControl> Frame(GraphicsContext& graphics) noexcept = 0;
        virtual void Stop() noexcept = 0;
        [[nodiscard]] virtual const renderer::IndexedQuad* GetQuad() const noexcept = 0;
        [[nodiscard]] virtual bool UsesWorld() const noexcept = 0;
        [[nodiscard]] virtual Status BindWorld(const engine::EngineHost& host, module::ScopeHandle world) noexcept = 0;
    };

    template <class Game>
    struct Model final : Callable
    {
        static constexpr bool kUsesWorld =
            requires(Game& game, const engine::EngineHost& host, module::ScopeHandle world) {
                { game.BindWorld(host, world) } noexcept -> std::same_as<Status>;
            };

        explicit Model(std::unique_ptr<Game> game) noexcept
            : Instance(std::move(game))
        {
        }
        [[nodiscard]] Status Start(std::string_view project, std::string_view scene) noexcept override
        {
            return Instance->Start(project, scene);
        }
        [[nodiscard]] Result<LoopControl> Frame(GraphicsContext& graphics) noexcept override
        {
            return Instance->Frame(graphics);
        }
        void Stop() noexcept override { Instance->Stop(); }
        [[nodiscard]] bool UsesWorld() const noexcept override
        {
            if constexpr (kUsesWorld && requires(const Game& game) {
                              { game.UsesWorld() } noexcept -> std::same_as<bool>;
                          })
            {
                return std::as_const(*Instance).UsesWorld();
            }
            return kUsesWorld;
        }
        [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle world) noexcept override
        {
            if constexpr (kUsesWorld)
            {
                return Instance->BindWorld(host, world);
            }
            return {};
        }
        [[nodiscard]] const renderer::IndexedQuad* GetQuad() const noexcept override
        {
            if constexpr (requires(const Game& game) {
                              { game.GetQuad() } noexcept -> std::same_as<const renderer::IndexedQuad*>;
                          })
            {
                return std::as_const(*Instance).GetQuad();
            }
            return nullptr;
        }
        std::unique_ptr<Game> Instance;
    };

    std::unique_ptr<Callable> Implementation;
    engine::EngineHost* WorldHost{};
    module::ScopeHandle Context;
    std::optional<module::ScopeAccess<ecs::World>> SimulationWorld;
};

using GameLoop = Status(const engine::EngineHost&, GameEntry&, renderer::RendererOpenDesc) noexcept;
// 仅在 Host Ready 后调用；开始、窗口循环与结束都在入口受保护的借用期内执行。
[[nodiscard]] PG_APPLICATION_API Status RunGame(engine::EngineHost& host, module::ModuleId owner,
                                                std::string_view project, std::string_view scene, GameLoop& loop,
                                                renderer::RendererOpenDesc desc = {}) noexcept;
[[nodiscard]] PG_APPLICATION_API Status RunGame(engine::EngineHost& host, module::ModuleId owner,
                                                std::string_view project, std::string_view scene, GameLoop& loop,
                                                renderer::RendererOpenDesc desc,
                                                const scene::SceneRecipe* recipe) noexcept;
} // namespace pg::app
