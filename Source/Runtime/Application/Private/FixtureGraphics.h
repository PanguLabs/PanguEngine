#pragma once

#include "GraphicsApplication.h"

#include <GameEntry.h>
#include <PanguApplication.h>
#include <RendererTypes.h>
#include <Result.h>

#include <memory>
#include <string_view>
#include <utility>

namespace pg::app::detail
{
class FixtureGame final
{
public:
    explicit FixtureGame(const renderer::IndexedQuad* quad = nullptr) noexcept
        : Quad(quad)
    {
    }
    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    [[nodiscard]] static Result<LoopControl> Frame(GraphicsContext& graphics) noexcept { return OnFrame(graphics); }
    static void Stop() noexcept {}
    [[nodiscard]] const renderer::IndexedQuad* GetQuad() const noexcept { return Quad; }

private:
    const renderer::IndexedQuad* Quad;
};

[[nodiscard]] inline Status RunFixtureGraphics(GraphicsApplicationPlatform& window) noexcept
{
#ifdef PG_APPLICATION_INDEXED_MESH
    auto game = std::make_unique<FixtureGame>(&kIndexedQuad);
#else
    auto game = std::make_unique<FixtureGame>();
#endif
    GameEntry fixture(std::move(game));
    return RunGraphicsApplication(window, fixture);
}
} // namespace pg::app::detail
