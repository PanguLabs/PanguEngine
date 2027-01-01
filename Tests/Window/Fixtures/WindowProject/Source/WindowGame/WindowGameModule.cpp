#include "WindowGameModule.h"
#include <ActionSet.h>
#include <ApplicationModule.h>
#include <DocumentSceneFrame.h>
#include <EcsModule.h>
#include <Error.h>
#include <GameEntry.h>
#include <InputAction.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <InputModule.h>
#include <ModuleDeclaration.h>
#include <ModuleDescriptor.h>
#include <PanguApplication.h>
#include <PanguPlatform.h>
#include <RegistrationContext.h>
#include <RenderScene.h>
#include <Result.h>
#include <SceneComponentBinding.h>
#include <ScopeAccess.h>
#include <ScopeBuildContext.h>
#include <ScopeIdentity.h>
#include <WindowRequests.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <WorldRenderScene.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <flecs.h> // IWYU pragma: keep
#include <memory>
#include <optional>
#include <print>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>

namespace pg::project::WindowGame
{
namespace
{
constexpr input::Action<input::Axis2, input::Behavior::kState> kMove{"WindowGame.Move"};
constexpr input::Action<bool, input::Behavior::kState> kFire{"WindowGame.Fire"};
constexpr module::DeclarationId kGameplayDeclaration{.Bytes = {std::byte{0xaf}, std::byte{0x17}}};
constexpr module::DeclarationId kSceneBridge{.Bytes = {std::byte{0xaf}, std::byte{0x18}}};
constexpr std::array kDependencies{
    module::ModuleDependency{.Id = app::kApplicationModuleId, .Version = {.Major = 1}},
    module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    module::ModuleDependency{.Id = input::kInputModuleId, .Version = {.Major = 1}},
};

void ReportPad(const input::StepView& actions)
{
    for (const auto& event : actions.RawEvents())
    {
        if (const auto* stick = std::get_if<input::GamepadStickEvent>(&event.Payload))
        {
            std::println("pad-stick={} raw={},{}", std::to_underlying(stick->Stick), stick->Value.X, stick->Value.Y);
        }
        if (const auto* trigger = std::get_if<input::GamepadTriggerEvent>(&event.Payload))
        {
            std::println("pad-trigger={} raw={}", std::to_underlying(trigger->Trigger), trigger->Value);
        }
    }
    const auto move = actions.Value(kMove);
    std::println("pad-move={},{} fire={} presses={}", move.X, move.Y, actions.Value(kFire), actions.PressCount(kFire));
}

struct Step
{
    std::string_view Name;
    app::WindowCommand Command;
};

class Game final
{
public:
    Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept
    {
        std::error_code error;
        Unbound = std::filesystem::exists("unbound-requests", error);
        Observed = std::filesystem::exists("observe-window", error);
        ObserveScene = std::filesystem::exists("observe-window-scene", error);
        std::puts("window-session-started");
        return {};
    }
    static bool UsesWorld() noexcept { return true; }
    Status BindWorld(const engine::EngineHost& host, module::ScopeHandle handle) noexcept
    {
        const auto access = ecs::AcquireWorld(host, handle);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        if (ObserveScene)
        {
            const auto bridge = app::WorldRenderScene::Acquire(host, handle, kModuleId, kSceneBridge);
            if (!bridge)
            {
                return std::unexpected(bridge.error());
            }
            Host = &host;
            WorldAccess = *access;
            SceneBridge = *bridge;
        }
        const auto world = access->TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        if (ObserveScene)
        {
            // flecs 的类型索引按模块缓存，材质查询前须在 WindowGame 内显式注册。
            (*world)->Native().component<scene::SceneRenderable>();
        }
        (*world)
            ->Native()
            .system("WindowGame.Step")
            .kind(EcsOnUpdate)
            .run(
                [this, simulation = &**world](auto& step)
                {
                    if (ObserveScene)
                    {
#if PG_PLATFORM_MACOS
                        const auto time = std::chrono::steady_clock::now().time_since_epoch();
                        std::println("window-stepped t-us={} dt-s={}",
                                     std::chrono::duration_cast<std::chrono::microseconds>(time).count(),
                                     step.delta_time());
#else
                        static_cast<void>(step);
                        std::puts("window-stepped");
#endif
                        std::fflush(stdout);
                    }
                    const auto view = app::ReadSimulationInput(*simulation);
                    if (view && view->Actions)
                    {
                        ReportPad(*view->Actions);
                        Advance(Unbound ? app::WindowRequests{} : view->Requests);
                    }
                });
        return {};
    }
    Result<app::LoopControl> Frame(app::GraphicsContext& graphics) noexcept
    {
        if (SubmitFailure)
        {
            return std::unexpected(*SubmitFailure);
        }
#if PG_PLATFORM_MACOS
        if (HoldingResumedFrame)
        {
            // 只保留首个恢复呈现供截取。观察器验证图像后才允许提交下一帧。
            std::error_code error;
            if (!std::filesystem::exists("resume-frame-sampled", error))
            {
                return app::LoopControl::kContinue;
            }
            HoldingResumedFrame = false;
        }
#endif
        app::LinearColor color{.A = 1};
        if (Observed)
        {
            color.R = Next < 2 ? 1.F : 0.F;
            color.G = Next == 2 ? 1.F : 0.F;
            color.B = Next > 2 ? 1.F : 0.F;
        }
        const auto frame = ObserveScene ? DrawWindowScene(graphics) : graphics.Present(color);
        if (!frame)
        {
            return std::unexpected(frame.error());
        }
        if (*frame == app::FrameResult::kPresentRequested)
        {
            std::puts("window-presented");
#if PG_PLATFORM_MACOS
            if (RestoredFrame && !ResumedFramePresented)
            {
                const auto time = std::chrono::steady_clock::now().time_since_epoch();
                std::println("window-first-resume-present t-us={} material=Textures/tile.png",
                             std::chrono::duration_cast<std::chrono::microseconds>(time).count());
                HoldingResumedFrame = true;
                ResumedFramePresented = true;
            }
#endif
        }
        std::fflush(stdout);
        return app::LoopControl::kContinue;
    }
    void Stop() noexcept
    {
        if (Pending && Complete() && Next == Steps.size())
        {
            std::puts("window-session-closed");
        }
    }

private:
    [[nodiscard]] Result<app::FrameResult> DrawWindowScene(app::GraphicsContext& graphics) noexcept
    {
        const auto world = WorldAccess.TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        const auto bridge = SceneBridge.TryBorrow();
        if (!bridge)
        {
            return std::unexpected(bridge.error());
        }
        if (Scene == renderer::SceneId{})
        {
            const auto scene = graphics.CreateScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            if (const auto bound = (*bridge)->Bind(*Host, *scene); !bound)
            {
                return std::unexpected(bound.error());
            }
            Scene = *scene;
        }
        // 保持同一 Recipe 实体及模型，只在窗口模式改变后替换材质。
        // 恢复后由观察器请求新材质，使组合器保留的旧缓冲无法通过截图检查。
        std::error_code error;
        RestoredFrame = RestoredFrame || std::filesystem::exists("restored-frame", error);
        const auto material = Next == 2 || RestoredFrame ? std::byte{1} : std::byte{0};
        (*world)->Native().each(
            [&](scene::SceneRenderable& visual)
            {
                // 两个候选材质均已显式发布，身份仅末字节不同。
                if (visual.Material.Product)
                {
                    visual.Material.Product->Asset.back() = material;
                }
            });
        return SceneFrame.Draw(graphics, **bridge, **world, Scene, false)
            .transform([](app::DocumentFrameResult result) { return result.Frame; });
    }

    static void ReportSizeRejection(const app::WindowRequests& requests, std::string_view phase)
    {
        const auto size = requests.Submit(app::SetContentSize{.Width = 640, .Height = 480});
        if (size && size->State() == app::RequestState::kRejected)
        {
            std::println("size-rejected={} id={} diagnostic={}", phase, size->Id(), size->Diagnostic());
        }
    }
    bool Complete()
    {
        if (!Pending)
        {
            return false;
        }
        const auto state = Pending->State();
        if (state == app::RequestState::kPending)
        {
            return false;
        }
        std::println("request={} id={} terminal={} confirmed={} diagnostic={}", Steps.at(Next).Name, Pending->Id(),
                     std::to_underlying(state), state == app::RequestState::kSucceeded, Pending->Diagnostic());
        Pending.reset();
        ++Next;
        return true;
    }
    void Advance(app::WindowRequests requests)
    {
        if (SubmitFailure || (Pending && !Complete()))
        {
            return;
        }
        if (Next == Steps.size())
        {
            return;
        }
        std::error_code error;
        if (Observed && !std::filesystem::exists(Steps.at(Next).Name, error))
        {
            return;
        }
        // 工作线程只持有请求端点，join 后主线程才检查票据。
        const std::jthread worker(
            [this, requests = std::move(requests)]
            {
                const bool restoring = Observed && Steps.at(Next).Name == "windowed";
                if (restoring)
                {
                    ReportSizeRejection(requests, "fullscreen");
                }
                auto ticket = requests.Submit(Steps.at(Next).Command);
                if (ticket)
                {
                    Pending.emplace(std::move(*ticket));
                    if (restoring)
                    {
                        ReportSizeRejection(requests, "switching");
                    }
                }
                else
                {
                    SubmitFailure = ticket.error();
                    std::println(stderr, "submit-failed command={} domain={:x} code={}", Steps.at(Next).Name,
                                 ticket.error().Domain().Value(), ticket.error().Code());
                }
            });
    }
    std::array<Step, 9> Steps = std::to_array<Step>({
        {.Name = "title", .Command = app::SetTitle{"Window Game"}},
        {.Name = "borderless", .Command = app::SetDisplayMode{true}},
        {.Name = "windowed", .Command = app::SetDisplayMode{false}},
        {.Name = "size", .Command = app::SetContentSize{.Width = 800, .Height = 600}},
        {.Name = "capture", .Command = app::SetMouseCapture{true}},
        {.Name = "release", .Command = app::SetMouseCapture{false}},
        {.Name = "relative", .Command = app::SetRelativeMouse{true}},
        {.Name = "absolute", .Command = app::SetRelativeMouse{false}},
        {.Name = "exit", .Command = app::ExitGame{}},
    });
    std::size_t Next{};
    const engine::EngineHost* Host{};
    module::ScopeAccess<ecs::World> WorldAccess;
    module::ScopeAccess<app::WorldRenderScene> SceneBridge;
    renderer::SceneId Scene;
    app::DocumentSceneFrame SceneFrame;
    std::optional<app::WindowRequest> Pending;
    std::optional<Error> SubmitFailure;
    bool Unbound{};
    bool Observed{};
    bool ObserveScene{};
    bool RestoredFrame{};
#if PG_PLATFORM_MACOS
    bool HoldingResumedFrame{};
    bool ResumedFramePresented{};
#endif
};
} // namespace

const module::ModuleDefinition* QueryModule() noexcept
{
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kModuleId,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "WindowGame",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> Status
        {
            const std::array actions{input::Describe(kMove), input::Describe(kFire)};
            if (const auto declared = input::DeclareActionSet(registration, kGameplayDeclaration, actions); !declared)
            {
                return declared;
            }
            if (const auto bridge = app::WorldRenderScene::Declare(registration, kSceneBridge); !bridge)
            {
                return bridge;
            }
            return registration.DeclareFactory(
                app::kGameEntryDeclaration, service::Scope::kHost,
                module::ScopeFactory{[](module::ScopeBuildContext& context) noexcept -> Status
                                     {
                                         const auto owned =
                                             context.Own(std::make_unique<app::GameEntry>(std::make_unique<Game>()));
                                         return owned ? Status{} : std::unexpected(owned.error());
                                     }},
                {}, "Game entry");
        },
    };
    return &kDefinition;
}
} // namespace pg::project::WindowGame
