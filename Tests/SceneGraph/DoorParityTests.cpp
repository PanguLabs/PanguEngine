#include "Actions.h"
#include "Door.h"
#include <ActionSet.h>
#include <ApplicationModule.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputAction.h>
#include <InputAssets.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <InputManifest.h>
#include <InputMapping.h>
#include <InputModule.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <RendererModule.h>
#include <Result.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneTransform.h>
#include <SceneWorkspace.h>
#include <SceneWorldPreparation.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <flecs.h> // IWYU pragma: keep
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
using project::OriginGame::kInteract;
using namespace scene;
constexpr AssetId kOrigin{.Low = 0x1000};
constexpr AssetId kPrefab{.Low = 0x2000};
const ObjectKey kDoor{.Placements = {}, .Node = {.Low = 0x1003}};
constexpr auto kDeltaSeconds = 0.25;
constexpr std::size_t kTranslationX = 12;
constexpr input::MappingId kMapping{.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}};
constexpr module::ModuleId kDoorFixture{.Bytes = {std::byte{0xe4}}};

[[nodiscard]] const module::ModuleDefinition* QueryDoorFixture() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = input::kInputModuleId, .Version = {.Major = 1}},
        module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kDoorFixture,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "DoorParity",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> pg::Status
        {
            const std::array actions{input::Describe(kInteract)};
            if (const auto result = input::DeclareActionSet(registration, {.Bytes = {std::byte{1}}}, actions); !result)
            {
                return result;
            }
            return DeclareSceneWorldPreparation(registration, {.Prepare = project::OriginGame::PrepareDoorWorld});
        },
    };
    return &kDefinition;
}

[[nodiscard]] std::string ReadFile(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] input::ReadAsset ReadAssets(const std::filesystem::path& root)
{
    return [root](std::string_view path) -> Result<std::vector<std::byte>>
    {
        const auto data = ReadFile(root / path);
        if (data.empty())
        {
            return std::unexpected(Error{ErrorDomainId::Constant<0x70672e646f6f72ULL>(), 1});
        }
        const auto bytes = std::as_bytes(std::span{data});
        return std::vector(bytes.begin(), bytes.end());
    };
}

struct Frame
{
    std::size_t Presses{};
    bool Held{};
    AffineTransform Pose;
};

[[nodiscard]] input::Event MakeEvent(input::EventPayload payload, input::DeviceId device = 1)
{
    return {.Timestamp = {}, .DeviceId = device, .WindowId = {}, .Payload = std::move(payload)};
}

void ObserveStep(ecs::World& world, const EntityRef& door, input::InputSystem& system, input::ContextId context,
                 std::span<const input::Event> events, Frame& frame)
{
    for (const auto& event : events)
    {
        ASSERT_TRUE(system.Submit(event, context));
    }
    unsigned observations{};
    // 在引擎实际借用 StepView 的时间点读取输入，随后采样提交后的变换。
    // NOLINTBEGIN(misc-include-cleaner) flecs.h 未标注 OnUpdate 和 iter 的重导出。
    const auto observer = world.Native()
                              .system()
                              .kind(flecs::OnUpdate)
                              .run(
                                  [&](flecs::iter&)
                                  {
                                      const auto step = app::ReadSimulationInput(world);
                                      ASSERT_TRUE(step && step->Actions);
                                      frame.Presses = step->Actions->PressCount(kInteract);
                                      frame.Held = step->Actions->Held(kInteract);
                                      ++observations;
                                  });
    // NOLINTEND(misc-include-cleaner)
    const auto advanced = app::AdvanceInputSimulation(world, kDeltaSeconds, system, context);
    observer.destruct();
    ASSERT_EQ(advanced, true);
    ASSERT_EQ(observations, 1U);
    const auto pose = world.Scenes().WorldTransform(door);
    ASSERT_TRUE(pose);
    frame.Pose = *pose;
}

// NOLINTBEGIN(bugprone-unchecked-optional-access) 由 ASSERT_TRUE 验证返回值后再借用。
TEST(DoorParity, CookedGameAndSourcePlayMatchEachStep)
{
    const std::filesystem::path assets{PG_DOOR_ASSETS};
    const std::filesystem::path recipes{PG_DOOR_RECIPES};
    const auto recipe = DecodeRecipe(ReadFile(recipes / "Scenes/origin.scene.recipe"));
    auto schema = DecodeProjectSceneSchema(ReadFile(assets / "Scenes/origin.schema.json"));
    ASSERT_TRUE(recipe);
    ASSERT_TRUE(schema);
    const input::InputManifest manifest{
        .Mappings = {{.Id = kMapping, .Path = "Input/Gameplay.input.json"}},
        .InitialMappings = {{.Id = kMapping}},
    };
    std::string diagnostic;
    const auto gameInputs = input::LoadRecipes(manifest, ReadAssets(recipes), diagnostic);
    ASSERT_TRUE(gameInputs) << diagnostic;
    const auto playInputs = input::LoadSources(manifest, ReadAssets(assets), diagnostic);
    ASSERT_TRUE(playInputs) << diagnostic;

    engine::EngineHost host;
    engine::HostOperationReport operations;
    constexpr std::array kQueries{
        ecs::QueryEcsModule, renderer::QueryRendererModule, input::QueryInputModule, app::QueryApplicationModule,
        QueryDoorFixture,
    };
    engine::HostStartupConfig startup{};
    startup.AdditionalResidentQueries = kQueries;
    startup.Logging.Enabled = log::OutputMask::kNone;
    ASSERT_TRUE(host.Start(startup, operations));
    const auto context = host.CreateContext(operations);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, operations);
    ASSERT_TRUE(scope);
    ASSERT_TRUE(PrepareSceneWorld(host, kDoorFixture, *scope));
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);

    SceneWorkspace workspace(std::move(*schema));
    ASSERT_TRUE(workspace.Register(kOrigin, assets / "Scenes/origin.scene.json"));
    ASSERT_TRUE(workspace.Register(kPrefab, assets / "Prefabs/panel.prefab.json"));
    ScenePlaySession play;
    SceneReport scenes;
    ASSERT_TRUE(play.OpenPreview(host, workspace, kOrigin, scenes, kDoorFixture));
    ASSERT_TRUE(play.RequestPlay());
    ASSERT_TRUE(play.PumpPlay(scenes));
    const auto playDoor = play.FindPlay({.Instance = {}, .Object = kDoor});
    ASSERT_TRUE(playDoor);

    {
        const auto gameWorld = access->TryBorrow();
        const auto playWorld = play.PlayWorld().TryBorrow();
        ASSERT_TRUE(gameWorld);
        ASSERT_TRUE(playWorld);
        auto& graph = (*gameWorld)->Scenes();
        std::vector<InstanceBinding> published;
        ASSERT_TRUE(LoadSceneRecipe(graph, *recipe, published, scenes));
        ASSERT_FALSE(published.empty());
        ASSERT_TRUE(published.front().Placement.empty());
        const auto gameDoor = graph.Find(published.front().Instance, kDoor);
        ASSERT_TRUE(gameDoor);
        const auto closed = graph.WorldTransform(*gameDoor);
        ASSERT_TRUE(closed);
        ASSERT_EQ((*playWorld)->Scenes().WorldTransform(*playDoor), closed);

        input::InputSystem gameSystem;
        input::InputSystem playSystem;
        const auto gameSession =
            input::OpenSession(host, gameSystem, gameInputs->Mappings, gameInputs->InitialMappings);
        const auto playSession =
            input::OpenSession(host, playSystem, playInputs->Mappings, playInputs->InitialMappings);
        ASSERT_TRUE(gameSession);
        ASSERT_TRUE(playSession);
        const auto gameContext = gameSession->Context();
        const auto playContext = playSession->Context();
        ASSERT_TRUE(gameSystem.SetFocus(gameContext));
        ASSERT_TRUE(playSystem.SetFocus(playContext));

        constexpr input::DeviceId kPad = 2;
        const auto pad = MakeEvent(
            input::DeviceConnectedEvent{.Sample = {.Kind = input::DeviceKind::kGamepad, .Name = "Pad", .Controls = {}}},
            kPad);
        const auto press = MakeEvent(input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = true});
        const auto release = MakeEvent(input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}});
        const auto padPress =
            MakeEvent(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth, .Down = true}, kPad);
        const auto padRelease = MakeEvent(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth}, kPad);
        struct Sample
        {
            std::vector<input::Event> Events;
            std::size_t Presses{};
            bool Held{};
            double Distance{};
        };
        const std::array samples{
            Sample{.Events = {pad, press}, .Presses = 1, .Held = true, .Distance = 0.09},
            Sample{.Events = {}, .Held = true, .Distance = 0.18},
            Sample{.Events = {release}, .Distance = 0.27},
            Sample{.Events = {padPress}, .Presses = 1, .Held = true, .Distance = 0.18},
            Sample{.Events = {padRelease}, .Distance = 0.09},
            Sample{.Events = {press, release, padPress, padRelease}, .Presses = 2},
            Sample{.Events = {}},
            Sample{.Events = {press, release}, .Presses = 1, .Distance = 0.09},
        };
        constexpr double kDoorScale = 0.36;
        double previous = closed->Elements.at(kTranslationX);
        for (std::size_t index = 0; index < samples.size(); ++index)
        {
            SCOPED_TRACE(index);
            const auto& sample = samples.at(index);
            Frame game;
            Frame pie;
            ASSERT_NO_FATAL_FAILURE(ObserveStep(**gameWorld, *gameDoor, gameSystem, gameContext, sample.Events, game));
            ASSERT_NO_FATAL_FAILURE(ObserveStep(**playWorld, *playDoor, playSystem, playContext, sample.Events, pie));
            EXPECT_EQ(game.Presses, sample.Presses);
            EXPECT_EQ(pie.Presses, sample.Presses);
            EXPECT_EQ(game.Held, sample.Held);
            EXPECT_EQ(pie.Held, sample.Held);
            EXPECT_EQ(game.Pose, pie.Pose);
            const auto x = game.Pose.Elements.at(kTranslationX);
            auto expectedPose = *closed;
            expectedPose.Elements.at(kTranslationX) += sample.Distance * kDoorScale;
            EXPECT_NEAR(x, expectedPose.Elements.at(kTranslationX), 1e-12);
            expectedPose.Elements.at(kTranslationX) = x;
            EXPECT_EQ(game.Pose, expectedPose);
            std::string_view direction = x > previous ? "opening" : "closing";
            if (x == previous)
            {
                direction = "still";
            }
            std::println("DoorParity step {} game/PIE presses={}/{} held={} direction={} x={:.6f} / {:.6f}", index,
                         game.Presses, pie.Presses, game.Held, direction, x, pie.Pose.Elements.at(kTranslationX));
            previous = x;
        }
    }
    ASSERT_TRUE(play.StopPlay(operations));
    ASSERT_TRUE(play.ClosePreview(operations));
    ASSERT_TRUE(host.BeginCloseScope(*context, operations));
    ASSERT_TRUE(host.TryFinishCloseScope(*context, operations));
    ASSERT_TRUE(host.BeginShutdown(operations));
    ASSERT_TRUE(host.TryFinishShutdown(operations));
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::editor
