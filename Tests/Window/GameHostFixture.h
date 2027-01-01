#pragma once
#include "../Input/Fixtures/InputProject/Actions.h"
#include "../Renderer/FakeFrameBackend.h"
#include "DesktopEvents.h"
#include "DesktopGame.h"
#include "DesktopSurface.h"
#include "Error.h"
#include "GameEntry.h"
#include "GamepadSource.h"
#include "InputAssets.h"
#include "InputEvent.h"
#include "InputModule.h"
#include "LogTypes.h"
#include "ModuleDescriptor.h"
#include "ModuleIdentity.h"
#include "NativeSurface.h"
#include "PanguApplication.h"
#include "RendererTypes.h"
#include "Result.h"
#include "ScopeIdentity.h"
#include "Window.h"
#include "WindowRequests.h"
#include "WindowTypes.h"
#include "WorldInput.h"
#include <ApplicationModule.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputMapping.h>
#include <ModuleError.h>
#include <RegistrationContext.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <SceneContentTypes.h>
#include <ScopeBuildContext.h>
#include <World.h>
#include <WorldAccess.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <flecs.h>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pg::app::detail::game_fixture
{
namespace fs = std::filesystem;
constexpr module::ModuleId kOwner{.Bytes = {std::byte{0xcc}}};
struct Observations
{
    unsigned Starts{}, WorldStarts{}, Stops{}, Destroyed{}, Frames{}, ProgressCalls{}, Count{};
};
// 每个测试在创建独立宿主之前清空当前模块的观测值。
inline Observations& Observed()
{
    static Observations counters;
    return counters;
}
struct Game
{
    Game() = default;
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    Game(Game&&) = delete;
    Game& operator=(Game&&) = delete;
    std::string Mode;
    ~Game() { ++Observed().Destroyed; }
    Status Start(std::string_view /*unused*/, std::string_view mode) noexcept
    {
        ++Observed().Starts;
        Mode = mode;
        if (mode == "reject")
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        return {};
    }
    [[nodiscard]] bool UsesWorld() const noexcept { return Mode == "scene"; }
    [[nodiscard]] const renderer::IndexedQuad* GetQuad() const noexcept
    {
        static constexpr renderer::IndexedQuad kQuad{.Indices = {0, 1, 2, 0, 2, 3}};
        return Mode == "indexed-mesh" || Mode == "mesh-transform" ? &kQuad : nullptr;
    }
    Result<FrameResult> Draw(GraphicsContext& graphics) const noexcept
    {
        constexpr LinearColor kClear{.A = 1};
        if (Mode == "triangle")
        {
            constexpr auto kVertices = std::to_array<TriangleVertex>({
                {.X = -0.75F, .Y = -0.25F, .Color = {.R = 1.F}},
                {.X = 0.25F, .Y = -0.25F, .Color = {.G = 1.F}},
                {.X = -0.25F, .Y = 0.75F, .Color = {.B = 1.F}},
            });
            return graphics.PresentTriangle(kClear, kVertices);
        }
        if (Mode == "indexed-mesh")
        {
            return graphics.PresentIndexedMesh(kClear);
        }
        if (Mode == "mesh-transform")
        {
            const renderer::MeshTransform transform{.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5F, 0, 0, 1}};
            return graphics.PresentIndexedMesh(kClear, transform);
        }
        return graphics.Present(kClear);
    }
    static Status BindWorld(const engine::EngineHost& host, module::ScopeHandle handle) noexcept
    {
        ++Observed().WorldStarts;
        const auto access = ecs::AcquireWorld(host, handle);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        const auto world = access->TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        (*world)
            ->Native()
            .system("InspectInput")
            .kind(EcsOnUpdate)
            .run(
                [simulation = &**world](auto&)
                {
                    const auto view = ReadSimulationInput(*simulation);
                    ASSERT_TRUE(view && view->Actions);
                    Observed().Count += view->Actions->PressCount(input_project::kInteract);
                    if (++Observed().ProgressCalls == 2)
                    {
                        EXPECT_TRUE(view->Requests.Submit(ExitGame{}));
                    }
                });
        return {};
    }
    Result<LoopControl> Frame(GraphicsContext& graphics) const noexcept
    {
        ++Observed().Frames;
        if (Mode == "error")
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        const auto frame = Draw(graphics);
        if (!frame)
        {
            if (Mode == "retirement-handled" && renderer::IsSurfaceRetirementPending(frame.error()))
            {
                EXPECT_EQ(Draw(graphics), frame);
                return LoopControl::kContinue;
            }
            return std::unexpected(frame.error());
        }
        const bool retrying = Mode == "retirement" || Mode == "retirement-handled";
        return Mode == "scene" || (retrying && *frame != FrameResult::kPresentRequested) ? LoopControl::kContinue
                                                                                         : LoopControl::kStop;
    }
    static void Stop() noexcept { ++Observed().Stops; }
};
inline const module::ModuleDefinition* QueryEntry() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = kApplicationModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kOwner,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "GameHost",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> Status
        {
            return registration.DeclareFactory(
                kGameEntryDeclaration, service::Scope::kHost,
                module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                                     {
                                         const auto owned =
                                             context.Own(std::make_unique<GameEntry>(std::make_unique<Game>()));
                                         return owned ? Status{} : std::unexpected(owned.error());
                                     }},
                {}, "Game");
        },
    };
    return &kDefinition;
}
struct Driver final : GameWindowDriver, GamepadSource
{
    window::Metrics Actual{.Id = 17, .Framebuffer = {.Width = 800, .Height = 600}, .Focused = true};
    unsigned Pumps{}, Waits{}, Polls{}, Closed{}, DrawableSteps{};
    bool BusyClose{};
    const renderer::detail::FakeFrameBackend* LostBackend{};
    const renderer::RendererSession* LostSession{};
    Status Apply(std::uint64_t /*token*/, const window::Control& /*control*/) override { return {}; }
    [[nodiscard]] window::Metrics Current() const noexcept override { return Actual; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {}; }
    Status Open(const window::Settings& settings, DesktopEvents& /*events*/) override
    {
        EXPECT_EQ(settings.Title, "Fixture");
        return {};
    }
    Status Pump(DesktopEvents& events) override
    {
        if (++Pumps == 1)
        {
            for (bool const down : {true, false, true})
            {
                events.Push(input::Event{
                    .Timestamp = {},
                    .DeviceId = 1,
                    .WindowId = 17,
                    .Payload = input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = down},
                });
            }
            return {};
        }
        Actual.Minimized = Pumps == 2;
        const auto resumed = Pumps == 3 ? window::EventKind::kRestored : window::EventKind::kCloseRequested;
        return events.OnWindow({
            .NativeGeneration = 17,
            .Actual = Actual,
            .Kind = Actual.Minimized ? window::EventKind::kMinimized : resumed,
            .Timestamp = {},
        });
    }
    Status Wait() override
    {
        ++Waits;
        return {};
    }
    Status Close() override
    {
        if (LostBackend != nullptr)
        {
            using renderer::detail::BackendCall;
            const auto& history = LostBackend->Observations().Events;
            EXPECT_EQ(std::ranges::count(history, BackendCall::kRetireSurface, &renderer::detail::BackendEvent::Call),
                      1);
            EXPECT_FALSE(history.empty());
            if (!history.empty())
            {
                EXPECT_EQ(history.back().Call, BackendCall::kClose);
                EXPECT_FALSE(history.back().Surface.IsValid());
            }
            EXPECT_FALSE(LostSession->DeviceLostError());
        }
        if (BusyClose)
        {
            BusyClose = false;
            return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
        }
        ++Closed;
        return {};
    }
    Result<Drawable> Borrow() override
    {
        if (!Actual.Minimized)
        {
            ++DrawableSteps;
        }
        return Drawable{
            .Surface = renderer::NativeSurface{renderer::MetalSurface{}},
            .Size = Actual.Minimized ? renderer::PixelSize{} : renderer::PixelSize{.Width = 800, .Height = 600},
        };
    }
    Result<PadSample> Read(std::uint32_t slot) override
    {
        if (slot == 0)
        {
            ++Polls;
        }
        return PadSample{};
    }
};
inline Result<input::MappingBundle> ReadParityInput(const fs::path& root, std::string& error,
                                                    std::vector<std::string>* reads = nullptr)
{
    constexpr std::array kSelected{input::MappingId{{1}}, input::MappingId{{2}}};
    constexpr std::array kInitial{input::MappingActivation{.Id = {{1}}}};
    const auto read = [&](std::string_view member) -> Result<std::vector<std::byte>>
    {
        if (reads != nullptr)
        {
            reads->emplace_back(member);
        }
        std::ifstream stream(root / member, std::ios::binary);
        if (!stream)
        {
            return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
        }
        const std::string bytes{std::istreambuf_iterator<char>{stream}, {}};
        std::vector<std::byte> result;
        result.reserve(bytes.size());
        std::ranges::transform(bytes, std::back_inserter(result),
                               [](char value) { return static_cast<std::byte>(value); });
        return result;
    };
    return input::LoadCookedMappings(kSelected, kInitial, read, error);
}
struct HostFixture
{
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    Driver Native;
    void Start()
    {
        Observed() = {};
        const std::array<module::QueryModuleFn, 6> queries{
            ecs::QueryEcsModule,    renderer::QueryRendererModule, input::QueryInputModule,
            QueryApplicationModule, input_project::QueryGame,      QueryEntry,
        };
        engine::HostStartupConfig config{};
        config.Logging.Enabled = log::OutputMask::kNone;
        config.Logging.Required = log::OutputMask::kNone;
        config.AdditionalResidentQueries = queries;
        ASSERT_TRUE(Host.Start(config, Report));
    }
    Status Run(std::string_view mode, const input::MappingBundle& inputs)
    {
        renderer::detail::FakeFrameBackend* backend{};
        auto session = renderer::detail::RendererSessionTestAccess::Make(backend);
        DesktopGame game({.Title = "Fixture"}, Native, Native, session);
        const scene::SceneRecipe recipe{};
        const renderer::RendererOpenDesc desc{};
        const auto result = game.Run(Host, kOwner, "fixture", mode, desc, mode == "scene" ? &recipe : nullptr, inputs);
        EXPECT_EQ(backend->Observations().SuccessfulSubmissions, result ? 1U : 0U);
        return result;
    }
    void Shutdown()
    {
        ASSERT_TRUE(Host.BeginShutdown(Report));
        ASSERT_TRUE(Host.TryFinishShutdown(Report));
        EXPECT_EQ(Observed().Destroyed, 1U);
    }
};
} // namespace pg::app::detail::game_fixture
