#include "Actions.h"
#include "Door.h"
#include "DoorReplay.h"
#include "OriginDoorWorkspace.h"
#include "StageRecipe.h"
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
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <flecs.h> // IWYU pragma: keep
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <optional>
#include <print>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
using project::OriginGame::kInteract;
using namespace scene;
constexpr AssetId kOrigin{.Low = 0x1000};
const ObjectKey kDoor{.Placements = {}, .Node = {.Low = 0x1003}};
constexpr auto kDeltaSeconds = 0.25;
constexpr std::size_t kTranslationX = 12;
constexpr input::MappingId kMapping{.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}};
constexpr module::ModuleId kDoorFixture{.Bytes = {std::byte{0xe4}}};

TEST(DoorParity, ReplayRejectsGaps)
{
    constexpr std::array kInvalidRows{
        "1\t0.25\t1\t1\t0.4824\n3\t0.25\t0\t0\t0.5148\n",
        "",
        "1\tNaN\t1\t1\t0.4824\n",
        "1\t0.25\t1\t1\tNaN\n",
        "1\t0.25\t1\t1\t0.4824\ttrailing\n",
        "1\t0.25\t-1\t1\t0.4824\n",
        "1\t0\t1\t1\t0.4824\n",
        "1\t0.25\t1\t2\t0.4824\n",
    };
    for (const auto* contents : kInvalidRows)
    {
        SCOPED_TRACE(contents);
        std::istringstream input{contents};
        const auto missingStep = door_replay::ReadSamples(input);
        EXPECT_FALSE(missingStep);
    }
}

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
    std::vector<input::TouchPhase> TouchPhases;
    std::vector<std::optional<input::CancelReason>> Cancellations;
};

[[nodiscard]] input::Event MakeEvent(input::EventPayload payload, input::DeviceId device = 1)
{
    return {.Timestamp = {}, .DeviceId = device, .WindowId = {}, .Payload = std::move(payload)};
}

void ObserveStep(ecs::World& world, const EntityRef& door, input::InputSystem& system, input::ContextId context,
                 std::span<const input::Event> events, Frame& frame, double deltaSeconds = kDeltaSeconds)
{
    for (const auto& event : events)
    {
        ASSERT_TRUE(system.Submit(event, context));
    }
    unsigned observations{};
    // 在引擎实际借用 StepView 的时间点读取输入，随后采样提交后的变换。
    // NOLINTBEGIN(misc-include-cleaner) flecs.h 未标注 OnUpdate 和 iter 的重导出。
    const auto observer =
        world.Native()
            .system()
            .kind(flecs::OnUpdate)
            .run(
                [&](flecs::iter&)
                {
                    const auto step = app::ReadSimulationInput(world);
                    ASSERT_TRUE(step && step->Actions);
                    frame.Presses = step->Actions->PressCount(kInteract);
                    frame.Held = step->Actions->Held(kInteract);
                    for (const auto& event : step->Actions->RawEvents())
                    {
                        if (const auto* touch = std::get_if<input::TouchEvent>(&event.Payload))
                        {
                            frame.TouchPhases.push_back(touch->Phase);
                        }
                    }
                    for (const auto& change : step->Actions->Changes())
                    {
                        if (change.Key == kInteract.Key && change.Kind == input::ChangeKind::kCanceled)
                        {
                            frame.Cancellations.push_back(change.Reason);
                        }
                    }
                    ++observations;
                });
    // NOLINTEND(misc-include-cleaner)
    const auto advanced = app::AdvanceInputSimulation(world, deltaSeconds, system, context);
    observer.destruct();
    ASSERT_EQ(advanced, true);
    ASSERT_EQ(observations, 1U);
    const auto pose = world.Scenes().WorldTransform(door);
    ASSERT_TRUE(pose);
    frame.Pose = *pose;
}

struct DoorWorld
{
    ecs::World* World{};
    EntityRef Door;
    input::InputSystem* System{};
    input::ContextId Context{};

    void Step(std::span<const input::Event> events, Frame& frame, double deltaSeconds = kDeltaSeconds) const
    {
        ObserveStep(*World, Door, *System, Context, events, frame, deltaSeconds);
    }
};

// NOLINTBEGIN(bugprone-unchecked-optional-access) 由 ASSERT_TRUE 验证返回值后再借用。
template <typename Run>
void WithDoorWorlds(Run run)
{
    const std::filesystem::path assets{PG_DOOR_ASSETS};
    const std::filesystem::path recipes{PG_DOOR_RECIPES};
    SceneRecipe recipe;
    ASSERT_NO_FATAL_FAILURE(scene::test::ReadStageRecipe(
        ReadFile(recipes / "Scenes/00000000000000000000000000001000.scene.recipe"), recipe, 4));
    auto schema = DecodeProjectSceneSchema(ReadFile(assets / "Scenes/Origin.schema"));
    ASSERT_TRUE(schema);
    const input::InputManifest manifest{
        .Mappings = {{.Id = kMapping, .Path = "Input/Gameplay.input"}},
        .InitialMappings = {{.Id = kMapping}},
    };
    std::string diagnostic;
    const auto gameInputs =
        input::LoadCookedMappings(std::array{kMapping}, manifest.InitialMappings, ReadAssets(recipes), diagnostic);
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

    EditorAssetIndex index;
    SceneWorkspace workspace(std::move(*schema));
    ASSERT_NO_FATAL_FAILURE(scene::test::RegisterOriginDoor(workspace, index, assets));
    ScenePlaySession play;
    SceneReport scenes;
    ASSERT_TRUE(play.OpenPreview(host, workspace, kOrigin, scenes, kDoorFixture));
    auto composed = workspace.Preview(kOrigin);
    ASSERT_TRUE(composed.Issues.empty());
    ASSERT_TRUE(play.RequestPlay(std::move(composed.Recipe), workspace.Revision()));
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
        ASSERT_TRUE(LoadSceneRecipe(graph, recipe, published, scenes));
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
        const DoorWorld game{.World = &**gameWorld, .Door = *gameDoor, .System = &gameSystem, .Context = gameContext};
        const DoorWorld pie{.World = &**playWorld, .Door = *playDoor, .System = &playSystem, .Context = playContext};
        run(game, pie, *closed);
    }
    ASSERT_TRUE(play.StopPlay(operations));
    ASSERT_TRUE(play.ClosePreview(operations));
    ASSERT_TRUE(host.BeginCloseScope(*context, operations));
    ASSERT_TRUE(host.TryFinishCloseScope(*context, operations));
    ASSERT_TRUE(host.BeginShutdown(operations));
    ASSERT_TRUE(host.TryFinishShutdown(operations));
}

[[nodiscard]] input::Event MakeKey(bool down)
{
    return MakeEvent(input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = down});
}

TEST(DoorParity, CookedGameAndSourcePlayMatchEachStep)
{
    WithDoorWorlds(
        [](const DoorWorld& gameWorld, const DoorWorld& playWorld, const AffineTransform& closed)
        {
            constexpr input::DeviceId kPad = 2;
            const auto pad = MakeEvent(
                input::DeviceConnectedEvent{
                    .Sample = {.Kind = input::DeviceKind::kGamepad, .Name = "Pad", .Controls = {}},
                },
                kPad);
            const auto press = MakeKey(true);
            const auto release = MakeKey(false);
            const auto padPress =
                MakeEvent(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth, .Down = true}, kPad);
            const auto padRelease =
                MakeEvent(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth}, kPad);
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
            double previous = closed.Elements.at(kTranslationX);
            for (std::size_t index = 0; index < samples.size(); ++index)
            {
                SCOPED_TRACE(index);
                const auto& sample = samples.at(index);
                Frame game;
                Frame pie;
                ASSERT_NO_FATAL_FAILURE(gameWorld.Step(sample.Events, game));
                ASSERT_NO_FATAL_FAILURE(playWorld.Step(sample.Events, pie));
                EXPECT_EQ(game.Presses, sample.Presses);
                EXPECT_EQ(pie.Presses, sample.Presses);
                EXPECT_EQ(game.Held, sample.Held);
                EXPECT_EQ(pie.Held, sample.Held);
                EXPECT_EQ(game.Pose, pie.Pose);
                const auto x = game.Pose.Elements.at(kTranslationX);
                auto expectedPose = closed;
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
        });
}

[[nodiscard]] input::Event MakeTouch(std::uint64_t contact, input::TouchPhase phase)
{
    return MakeEvent(input::TouchEvent{.Contact = contact, .Phase = phase, .Position = {.X = 2.F}});
}

void CompareTouchAndKeyboard(const DoorWorld& game, const DoorWorld& play, const AffineTransform& closed)
{
    using enum input::TouchPhase;
    const auto press = MakeKey(true);
    const auto release = MakeKey(false);
    struct Sample
    {
        std::vector<input::Event> Touch;
        std::vector<input::Event> Keyboard;
        double Distance{};
    };
    const std::array samples{
        Sample{.Touch = {MakeTouch(1, kStart)}, .Keyboard = {press}, .Distance = 0.09},
        Sample{.Touch = {MakeTouch(2, kStart)}, .Keyboard = {}, .Distance = 0.18},
        Sample{.Touch = {MakeTouch(1, kEnd)}, .Keyboard = {release}, .Distance = 0.27},
        Sample{.Touch = {MakeTouch(2, kMove), MakeTouch(3, kStart)}, .Keyboard = {}, .Distance = 0.36},
        Sample{
            .Touch = {MakeTouch(2, kEnd), MakeTouch(3, kEnd), MakeTouch(4, kStart)},
            .Keyboard = {press},
            .Distance = 0.27,
        },
    };
    constexpr double kDoorScale = 0.36;
    std::vector<std::size_t> presses;
    std::vector<bool> held;
    std::vector<double> x;
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        SCOPED_TRACE(index + 1);
        const auto& sample = samples.at(index);
        Frame touch;
        Frame keyboard;
        ASSERT_NO_FATAL_FAILURE(game.Step(sample.Touch, touch));
        ASSERT_NO_FATAL_FAILURE(play.Step(sample.Keyboard, keyboard));
        EXPECT_EQ(touch.Presses, keyboard.Presses);
        EXPECT_EQ(touch.Held, keyboard.Held);
        EXPECT_EQ(touch.Pose, keyboard.Pose);
        presses.push_back(touch.Presses);
        held.push_back(touch.Held);
        x.push_back(touch.Pose.Elements.at(kTranslationX));
        auto expected = closed;
        EXPECT_NEAR(x.back(), expected.Elements.at(kTranslationX) + (sample.Distance * kDoorScale), 1e-12);
        expected.Elements.at(kTranslationX) = x.back();
        EXPECT_EQ(touch.Pose, expected);
    }
    EXPECT_EQ(presses, (std::vector<std::size_t>{1, 0, 0, 0, 1}));
    EXPECT_EQ(held, (std::vector<bool>{true, true, false, false, true}));
    EXPECT_NEAR(x.at(4), 0.45 + (0.27 * 0.36), 1e-12);

    Frame doubleTap;
    Frame keyboard;
    const std::array taps{
        MakeTouch(4, kEnd), // 结束固定向量留下的触摸组。
        MakeTouch(5, kStart), MakeTouch(5, kEnd), MakeTouch(6, kStart), MakeTouch(6, kEnd),
    };
    ASSERT_NO_FATAL_FAILURE(game.Step(taps, doubleTap));
    ASSERT_NO_FATAL_FAILURE(play.Step(std::array{release, press, release, press, release}, keyboard));
    EXPECT_EQ(doubleTap.Presses, 2U);
    EXPECT_EQ(doubleTap.Presses, keyboard.Presses);
    EXPECT_FALSE(doubleTap.Held);
    EXPECT_EQ(doubleTap.Pose, keyboard.Pose);

    Frame canceledBeforeStep;
    ASSERT_NO_FATAL_FAILURE(game.Step(std::array{MakeTouch(7, kStart), MakeTouch(7, kCancel)}, canceledBeforeStep));
    ASSERT_NO_FATAL_FAILURE(play.Step({}, keyboard));
    EXPECT_EQ(canceledBeforeStep.Presses, 0U);
    EXPECT_FALSE(canceledBeforeStep.Held);
    EXPECT_EQ(canceledBeforeStep.TouchPhases, (std::vector{kStart, kCancel}));
    EXPECT_TRUE(canceledBeforeStep.Cancellations.empty());
    EXPECT_EQ(canceledBeforeStep.Pose, keyboard.Pose);

    Frame delivered;
    ASSERT_NO_FATAL_FAILURE(game.Step(std::array{MakeTouch(8, kStart)}, delivered));
    ASSERT_NO_FATAL_FAILURE(play.Step(std::array{press}, keyboard));
    EXPECT_EQ(delivered.Presses, 1U);
    EXPECT_TRUE(delivered.Held);
    EXPECT_EQ(delivered.Pose, keyboard.Pose);
    Frame canceledAfterStep;
    ASSERT_NO_FATAL_FAILURE(game.Step(std::array{MakeTouch(8, kCancel)}, canceledAfterStep));
    ASSERT_NO_FATAL_FAILURE(play.Step(std::array{release}, keyboard));
    EXPECT_EQ(canceledAfterStep.Presses, 0U);
    EXPECT_FALSE(canceledAfterStep.Held);
    EXPECT_EQ(canceledAfterStep.Cancellations, (std::vector{std::optional{input::CancelReason::kSystemCanceled}}));
    EXPECT_EQ(canceledAfterStep.Pose, keyboard.Pose);

    ASSERT_TRUE(game.System->Submit(MakeTouch(9, kStart), game.Context));
    ASSERT_TRUE(game.System->SetSuspended(game.Context, true));
    ASSERT_TRUE(game.System->SetSuspended(game.Context, false));
    Frame resumed;
    const std::array staleTouch{MakeTouch(9, kMove), MakeTouch(9, kEnd)};
    ASSERT_NO_FATAL_FAILURE(game.Step(staleTouch, resumed));
    ASSERT_NO_FATAL_FAILURE(play.Step({}, keyboard));
    EXPECT_EQ(resumed.Presses, 0U);
    EXPECT_FALSE(resumed.Held);
    EXPECT_TRUE(resumed.TouchPhases.empty());
    EXPECT_TRUE(resumed.Cancellations.empty());
    EXPECT_EQ(resumed.Pose, keyboard.Pose);
}

void ReplayDoor(const DoorWorld& game, std::span<const DoorSample> samples)
{
    bool held = false;
    for (const auto& sample : samples)
    {
        SCOPED_TRACE(std::format("回放第 {} 步", sample.Step));
        std::vector<input::Event> events;
        for (std::size_t press = 0; press < sample.Presses; ++press)
        {
            if (held)
            {
                events.push_back(MakeKey(false));
            }
            events.push_back(MakeKey(true));
            held = true;
        }
        if (held && !sample.Held)
        {
            events.push_back(MakeKey(false));
            held = false;
        }
        Frame keyboard;
        ASSERT_NO_FATAL_FAILURE(game.Step(events, keyboard, sample.DeltaSeconds));
        EXPECT_EQ(keyboard.Presses, sample.Presses);
        EXPECT_EQ(keyboard.Held, sample.Held);
        EXPECT_NEAR(keyboard.Pose.Elements.at(kTranslationX), sample.X, 1e-6);
    }
}

TEST(DoorParity, TouchMatchesKeyboard)
{
    ASSERT_NO_FATAL_FAILURE(WithDoorWorlds(CompareTouchAndKeyboard));
    // NOLINTNEXTLINE(concurrency-mt-unsafe) CTest 提供固定环境变量，测试运行期间没有环境写入。
    const auto* replay = std::getenv("PANGU_DOOR_REPLAY");
    if (replay == nullptr)
    {
        return;
    }
    const auto samples = ReadDoorReplay(replay);
    ASSERT_TRUE(samples) << "无法读取门回放文件 " << replay << "（文件缺失、读取失败或 TSV 格式错误）";
    std::println("Door replay {} steps={}", replay, samples->size());
    WithDoorWorlds([&](const DoorWorld& game, const DoorWorld&, const AffineTransform&)
                   { ReplayDoor(game, *samples); });
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::editor
