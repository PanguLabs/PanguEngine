#pragma once

#include <ApplicationModule.h>
#include <GameEntry.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <ScopeBuildContext.h>
#include <ScopeIdentity.h>

#include <array>
#include <expected>
#include <filesystem>
#include <memory>
#include <string_view>
#include <system_error>

namespace pg::fixture
{
constexpr std::array kGameDependencies{
    module::ModuleDependency{.Id = app::kApplicationModuleId, .Version = {.Major = 1}},
};

class Game final
{
public:
    [[nodiscard]] Status Start([[maybe_unused]] std::string_view project,
                               [[maybe_unused]] std::string_view scene) noexcept
    {
        return {};
    }
    void Stop() noexcept {}
    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        constexpr auto kVertices = std::to_array<app::TriangleVertex>({
            {.X = -0.875F, .Y = -0.5F, .Color = {.B = 1, .A = 1}},
            {.X = -0.125F, .Y = -0.5F, .Color = {.B = 1, .A = 1}},
            {.X = -0.5F, .Y = 0.5F, .Color = {.B = 1, .A = 1}},
        });
        const auto frame = graphics.PresentTriangle({.A = 1}, kVertices);
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        std::error_code error;
        return std::filesystem::exists("stop", error) ? app::LoopControl::kStop : app::LoopControl::kContinue;
    }
};
[[nodiscard]] static Status RegisterGame(module::RegistrationContext& registration,
                                         [[maybe_unused]] std::string_view label) noexcept
{
    return registration.DeclareFactory(
        app::kGameEntryDeclaration, service::Scope::kHost,
        module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                             {
                                 const auto owned =
                                     context.Own(std::make_unique<app::GameEntry>(std::make_unique<Game>()));
                                 return owned ? Status{} : std::unexpected(owned.error());
                             }},
        {}, "Shader fixture game");
}
} // namespace pg::fixture
