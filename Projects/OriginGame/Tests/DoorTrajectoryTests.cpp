#include "Actions.h"
#include "DoorInput.h"
#include "OriginGameModule.h"

#include <DesktopLaunch.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputAssets.h>
#include <InputEvent.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <PanguApplication.h>
#include <ProjectSelection.h>
#include <Result.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming) -- 与项目模块命名空间一致。
namespace pg::project::OriginGame
{
namespace
{
using namespace door_fixture;
constexpr scene::AssetId kScene{.Low = 0x1000};
constexpr scene::AssetId kPanel{.Low = 0x2000};
const scene::ObjectKey kLeft{.Placements = {}, .Node = {.Low = 0x1002}};
const scene::ObjectKey kDoor{.Placements = {}, .Node = {.Low = 0x1003}};
// 在 GameEntry 加载 Recipe 前订阅实例通知，保留可用于观测的根实例。
class GameDocumentProbe final
{
public:
    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    [[nodiscard]] static Result<app::LoopControl> Frame(app::GraphicsContext& /*graphics*/) noexcept
    {
        return app::LoopControl::kContinue;
    }
    void Stop() noexcept { Changes.reset(); }

    [[nodiscard]] Status BindWorld(const engine::EngineHost& host, module::ScopeHandle scope) noexcept
    {
        const auto access = ecs::AcquireWorld(host, scope);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        World = *access;
        const auto borrowed = World.TryBorrow();
        if (!borrowed)
        {
            return std::unexpected(borrowed.error());
        }
        auto changes = (*borrowed)->Scenes().Subscribe(
            scene::SceneListener{[this](const scene::SceneChange& change) noexcept
                                 {
                                     if (change.Kind == scene::SceneChangeKind::kAdded && !Root.has_value())
                                     {
                                         Root = change.Instance;
                                     }
                                 }});
        if (!changes)
        {
            return std::unexpected(changes.error());
        }
        Changes.emplace(std::move(*changes));
        return {};
    }

    [[nodiscard]] const module::ScopeAccess<ecs::World>& Access() const noexcept { return World; }
    [[nodiscard]] std::optional<scene::SceneInstanceId> RootInstance() const noexcept { return Root; }

private:
    module::ScopeAccess<ecs::World> World;
    std::optional<scene::SceneInstanceId> Root;
    std::optional<scene::Subscription> Changes;
};

// NOLINTBEGIN(bugprone-unchecked-optional-access) ASSERT_TRUE 验证后才读取。
TEST(DoorTrajectory, GameplayRegistration)
{
    std::string diagnostic;
    project::ProjectSelection selection;
    ASSERT_TRUE(project::ReadDesktopSettings(ReadBytes(PANGU_DOOR_PROJECT_SETTINGS), selection, diagnostic))
        << diagnostic;
    const auto& manifest = selection.Input;
    const auto sources = input::LoadSources(manifest, ReadInputAssets(PANGU_DOOR_TEST_ASSET_ROOT), diagnostic);
    ASSERT_TRUE(sources) << diagnostic;
    const auto recipes = input::LoadRecipes(manifest, ReadInputAssets(PANGU_DOOR_COMPILED_ROOT), diagnostic);
    ASSERT_TRUE(recipes) << diagnostic;

    for (const bool registered : {false, true})
    {
        SCOPED_TRACE(registered);
        engine::EngineHost host;
        engine::HostOperationReport report;
        const std::span<const module::QueryModuleFn> queries{kQueries};
        const engine::HostStartupConfig startup{
            .AdditionalResidentQueries = registered ? queries : queries.first(queries.size() - 1),
            .ResidentBindings = {},
            .Modules = {},
            .ModuleBindings = {},
            .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
        };
        ASSERT_TRUE(host.Start(startup, report));
        for (const auto* bundle : {&*sources, &*recipes})
        {
            SCOPED_TRACE(bundle == &*sources ? "Assets" : "CompiledAssets");
            ASSERT_EQ(bundle->InitialMappings.size(), 1U);
            EXPECT_EQ(bundle->InitialMappings.front().Priority, 0);
            input::InputSystem system;
            const auto session = input::OpenSession(host, system, bundle->Mappings, bundle->InitialMappings);
            if (!registered)
            {
                EXPECT_FALSE(session);
                EXPECT_NE(system.LastDiagnostic().find("引用未声明的动作：OriginGame.Interact"), std::string::npos);
                continue;
            }

            ASSERT_TRUE(session) << system.LastDiagnostic();
            const auto context = session->Context();
            ASSERT_TRUE(system.SetFocus(context));
            constexpr input::DeviceId kKeyboard = 1;
            constexpr input::DeviceId kGamepad = 2;
            constexpr input::DeviceId kTouch = 3;
            constexpr auto kContact = 1U;
            const auto submit = [&](input::EventPayload payload, input::DeviceId device)
            {
                return system.Submit(
                    {.Timestamp = {}, .DeviceId = device, .WindowId = {}, .Payload = std::move(payload)}, context);
            };
            ASSERT_TRUE(submit(
                input::DeviceConnectedEvent{
                    .Sample = {.Kind = input::DeviceKind::kGamepad, .Name = "Pad", .Controls = {}}},
                kGamepad));
            for (const bool down : {true, false})
            {
                ASSERT_TRUE(submit(input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = down},
                                   kKeyboard));
            }
            for (const bool down : {true, false})
            {
                ASSERT_TRUE(submit(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth, .Down = down},
                                   kGamepad));
            }
            for (const auto phase : {input::TouchPhase::kStart, input::TouchPhase::kEnd})
            {
                ASSERT_TRUE(submit(input::TouchEvent{.Contact = kContact, .Phase = phase, .Position = {}}, kTouch));
            }
            {
                const auto view = system.BeginStep(context);
                ASSERT_TRUE(view);
                const auto step = *view;
                EXPECT_EQ(step.PressCount(kInteract), 3U);
                EXPECT_FALSE(step.Held(kInteract));
            }
            ASSERT_TRUE(system.EndStep(context));
        }
        ASSERT_TRUE(host.BeginShutdown(report));
        ASSERT_TRUE(host.TryFinishShutdown(report));
    }
}

TEST(DoorTrajectory, GameEntryAndEditorPlayMatchEveryFixedStep)
{
    const auto assets = std::filesystem::path{PANGU_DOOR_TEST_ASSET_ROOT};
    const auto recipe = scene::DecodeRecipe(ReadBytes(PANGU_DOOR_TEST_RECIPE));
    auto schema = scene::DecodeProjectSceneSchema(ReadBytes(assets / "Scenes/origin.schema.json"));
    ASSERT_TRUE(recipe);
    ASSERT_TRUE(schema);

    engine::EngineHost host;
    engine::HostOperationReport report;
    const engine::HostStartupConfig startup{
        .AdditionalResidentQueries = kQueries,
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    ASSERT_TRUE(host.Start(startup, report));

    DoorInput deployed;
    DoorInput source;
    ASSERT_NO_FATAL_FAILURE(deployed.Open(host, true));
    ASSERT_NO_FATAL_FAILURE(source.Open(host));
    auto probe = std::make_unique<GameDocumentProbe>();
    const auto* gameWorld = probe.get();
    app::GameEntry game(std::move(probe));
    ASSERT_TRUE(game.Start("OriginGame", "Scenes/origin.scene.json"));
    ASSERT_TRUE(game.StartWorld(host, kModuleId, &*recipe));
    const auto gameRoot = gameWorld->RootInstance();
    ASSERT_TRUE(gameRoot);

    editor::SceneWorkspace workspace(std::move(*schema));
    ASSERT_TRUE(workspace.Register(kScene, assets / "Scenes/origin.scene.json"));
    ASSERT_TRUE(workspace.Register(kPanel, assets / "Prefabs/panel.prefab.json"));
    editor::ScenePlaySession editor;
    scene::SceneReport sceneReport;
    ASSERT_TRUE(editor.OpenPreview(host, workspace, kScene, sceneReport, kModuleId));
    ASSERT_TRUE(sceneReport.Issues.empty());
    ASSERT_TRUE(editor.RequestPlay());
    ASSERT_TRUE(editor.PumpPlay(sceneReport));
    ASSERT_TRUE(sceneReport.Issues.empty());

    {
        const auto gameAccess = gameWorld->Access().TryBorrow();
        const auto playAccess = editor.PlayWorld().TryBorrow();
        ASSERT_TRUE(gameAccess);
        ASSERT_TRUE(playAccess);
        const auto& gameGraph = (*gameAccess)->Scenes();
        const auto& playGraph = (*playAccess)->Scenes();
        const auto gameLeft = gameGraph.Find(*gameRoot, kLeft);
        const auto gameDoor = gameGraph.Find(*gameRoot, kDoor);
        const auto playLeft = editor.FindPlay({.Instance = {}, .Object = kLeft});
        const auto playDoor = editor.FindPlay({.Instance = {}, .Object = kDoor});
        ASSERT_TRUE(gameLeft);
        ASSERT_TRUE(gameDoor);
        ASSERT_TRUE(playLeft);
        ASSERT_TRUE(playDoor);
        EXPECT_NE(gameDoor->World, playDoor->World);
        const auto closed = gameGraph.WorldTransform(*gameDoor);
        const auto fixedLeft = gameGraph.WorldTransform(*gameLeft);
        ASSERT_TRUE(closed);
        ASSERT_TRUE(fixedLeft);
        EXPECT_EQ(playGraph.WorldTransform(*playDoor), closed);

        constexpr std::array<input::KeyEvent, 0> kEmpty{};
        constexpr std::array kPressed{kPress};
        constexpr std::array kReleased{kRelease};
        const std::array<std::span<const input::KeyEvent>, 12> transitions{
            kPressed, kReleased, kEmpty, kPressed, kReleased, kEmpty,
            kPressed, kReleased, kEmpty, kEmpty,   kEmpty,    kEmpty,
        };
        constexpr std::array kTravelled{0.09, 0.18, 0.27, 0.18, 0.09, 0.0, 0.09, 0.18, 0.27, 0.36, 0.42, 0.42};
        constexpr std::size_t kXTranslation = 12;
        constexpr double kDoorScale = 0.36;
        for (std::size_t step = 0; step < transitions.size(); ++step)
        {
            SCOPED_TRACE(step);
            for (const auto& event : transitions.at(step))
            {
                ASSERT_TRUE(deployed.Submit(event));
                ASSERT_TRUE(source.Submit(event));
            }
            ASSERT_EQ(game.AdvanceInput(kStep, deployed.System, deployed.Context, {}), true);
            ASSERT_EQ(app::AdvanceInputSimulation(**playAccess, kStep, source.System, source.Context), true);
            const auto gamePose = gameGraph.WorldTransform(*gameDoor);
            const auto playPose = playGraph.WorldTransform(*playDoor);
            ASSERT_TRUE(gamePose);
            ASSERT_TRUE(playPose);
            EXPECT_EQ(playPose, gamePose);
            const double expectedX = closed->Elements.at(kXTranslation) + (kDoorScale * kTravelled.at(step));
            EXPECT_NEAR(gamePose->Elements.at(kXTranslation), expectedX, 1e-12);
            EXPECT_EQ(gameGraph.WorldTransform(*gameLeft), fixedLeft);
            EXPECT_EQ(playGraph.WorldTransform(*playLeft), fixedLeft);
        }
    }
    ASSERT_TRUE(editor.StopPlay(report));
    ASSERT_TRUE(editor.ClosePreview(report));
    ASSERT_TRUE(game.FinishWorld());
    game.Stop();
    source.Close();
    deployed.Close();
    ASSERT_TRUE(host.BeginShutdown(report));
    ASSERT_TRUE(host.TryFinishShutdown(report));
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::project::OriginGame
