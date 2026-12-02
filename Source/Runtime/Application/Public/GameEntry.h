#pragma once

#include <ModuleDeclaration.h>
#include <ModuleIdentity.h>
#include <PanguApplication.h> // IWYU pragma: export

#include <concepts>
#include <cstddef>
#include <memory>
#include <string_view>
#include <utility>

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
    };

    template <class Game>
    struct Model final : Callable
    {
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
};

using GameLoop = Status(const engine::EngineHost&, GameEntry&, renderer::RendererOpenDesc) noexcept;
// 仅在 Host Ready 后调用；开始、窗口循环与结束都在入口受保护的借用期内执行。
[[nodiscard]] PG_APPLICATION_API Status RunGame(const engine::EngineHost& host, module::ModuleId owner,
                                                std::string_view project, std::string_view scene, GameLoop& loop,
                                                renderer::RendererOpenDesc desc = {}) noexcept;
} // namespace pg::app
