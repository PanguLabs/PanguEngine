#pragma once

#include <ApplicationModule.h>
#include <GameEntry.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <ScopeBuildContext.h>

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <print>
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
    explicit Game(std::string_view label) noexcept
        : Label(label)
    {
    }
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    Game(Game&&) = delete;
    Game& operator=(Game&&) = delete;
    ~Game() { std::println("game {} destroy", Label); }
    [[nodiscard]] Status Start(std::string_view project, std::string_view scene) noexcept
    {
        std::println("game {} start {} {}", Label, project, scene);
        FailFrame = scene == "FailFrame";
        DrawTriangle = scene == "triangle" || scene == "center-triangle";
        CenterTriangle = scene == "center-triangle";
        DrawClear = scene == "packaged-clear";
        return scene == "FailStart" ? Status{std::unexpected(kFailure)} : Status{};
    }

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (++FrameAttempts == 1)
        {
            std::println("game {} frame", Label);
        }
        if (FailFrame)
        {
            return std::unexpected(kFailure);
        }
        if (DrawTriangle || DrawClear)
        {
            // 默认片元着色器输出顶点白色，可与项目夹具的单色着色器区分。
            auto vertices = std::to_array<app::TriangleVertex>({
                {.X = -0.875F, .Y = -0.5F, .Color = {.R = 1, .G = 1, .B = 1, .A = 1}},
                {.X = -0.125F, .Y = -0.5F, .Color = {.R = 1, .G = 1, .B = 1, .A = 1}},
                {.X = -0.5F, .Y = 0.5F, .Color = {.R = 1, .G = 1, .B = 1, .A = 1}},
            });
            if (CenterTriangle)
            {
                for (auto& vertex : vertices)
                {
                    vertex.X += 0.5F;
                }
            }
            const auto frame =
                DrawTriangle ? graphics.PresentTriangle({.A = 1}, vertices) : graphics.Present({.R = 1, .A = 1});
            if (!frame)
            {
                ++Failures;
                return std::unexpected(frame.error());
            }
            if (*frame == app::FrameResult::kPresentRequested)
            {
                ++Presented;
                if (Presented == 1 || Presented % 30 == 0)
                {
                    std::println("first-triangle present-request-progress={}", Presented);
                    std::fflush(stdout);
                }
            }
            else
            {
                ++Skipped;
            }
            std::error_code error;
            return std::filesystem::exists("stop", error) ? app::LoopControl::kStop : app::LoopControl::kContinue;
        }
        const auto presented = graphics.Present({});
        if (!presented)
        {
            return std::unexpected(presented.error());
        }
        if (*presented == app::FrameResult::kPresentRequested)
        {
            std::println("game {} present requested", Label);
            return app::LoopControl::kStop;
        }
        if (FrameAttempts >= kMaxFrameAttempts)
        {
            std::println(stderr, "game {} did not request presentation in {} frames", Label, FrameAttempts);
            return std::unexpected(kNoPresentation);
        }
        return app::LoopControl::kContinue;
    }

    void Stop() noexcept
    {
        if (DrawTriangle || DrawClear)
        {
            std::println("first-triangle present-requests={} skipped={} failures={}", Presented, Skipped, Failures);
        }
        std::println("game {} stop", Label);
    }

private:
    static constexpr Error kFailure{ErrorDomainId::Constant<0x70672e67616d65ULL>(), 1};
    std::string_view Label;
    static constexpr Error kNoPresentation{ErrorDomainId::Constant<0x70672e67616d65ULL>(), 2};
    static constexpr unsigned kMaxFrameAttempts = 120;
    unsigned FrameAttempts{};
    unsigned Presented{};
    unsigned Skipped{};
    unsigned Failures{};
    bool FailFrame{};
    bool DrawTriangle{};
    bool CenterTriangle{};
    bool DrawClear{};
};

class ModuleLifetime final
{
public:
    explicit ModuleLifetime(std::string_view label) noexcept
        : Label(label)
    {
    }
    ModuleLifetime(const ModuleLifetime&) = delete;
    ModuleLifetime& operator=(const ModuleLifetime&) = delete;
    ModuleLifetime(ModuleLifetime&&) = delete;
    ModuleLifetime& operator=(ModuleLifetime&&) = delete;
    ~ModuleLifetime() { std::println("game {} unload", Label); }

private:
    std::string_view Label;
};

[[nodiscard]] static Status RegisterGame(module::RegistrationContext& registration, std::string_view label) noexcept
{
#ifdef _WIN32
    std::array<char, 16> value{};
    std::size_t size{};
    const auto read = ::getenv_s(&size, value.data(), value.size(), "PANGU_GAME_ENTRY_FIXTURE");
    const std::string_view mode = read == 0 && size > 0 ? std::string_view{value.data(), size - 1} : "";
#else
    const auto* value = std::getenv("PANGU_GAME_ENTRY_FIXTURE");
    const std::string_view mode = value != nullptr ? value : "";
#endif
    if (mode == "missing")
    {
        return {};
    }
    const auto declare = [&registration, label]
    {
        return registration.DeclareFactory(
            app::kGameEntryDeclaration, service::Scope::kHost,
            module::ScopeFactory{[label](module::ScopeBuildContext& context) noexcept -> Status
                                 {
                                     static const ModuleLifetime kLifetime{label};
                                     const auto owned =
                                         context.Own(std::make_unique<app::GameEntry>(std::make_unique<Game>(label)));
                                     return owned ? Status{} : std::unexpected(owned.error());
                                 }},
            {}, "Game entry");
    };
    const auto registered = declare();
    return registered && mode == "duplicate" ? declare() : registered;
}
} // namespace pg::fixture
