#include "Actions.h"
#include "Door.h"
#include "DoorInput.h"
#include "GraphicsApplication.h"
#include "NativeSurface.h"
#include <InputEvent.h>
#include <optional>

#include <EcsError.h>
#include <EngineHost.h>
#include <GameEntry.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <LogTypes.h>
#include <PanguApplication.h>
#include <RendererAccess.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScopeAccess.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <WorldAccess.h>
#include <WorldInput.h>
#include <array>
#include <cstddef>
#include <expected>
#include <flecs.h> // IWYU pragma: keep
#include <gtest/gtest.h>
#include <memory>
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
constexpr scene::AssetId kAsset{.Low = 0x1000};
const scene::ObjectKey kLeft{.Placements = {}, .Node = {.Low = 0x1002}};
const scene::ObjectKey kRight{.Placements = {}, .Node = {.Low = 0x1003}};
const scene::ObjectKey kBlocker{.Placements = {}, .Node = {.Low = 0x1004}};
constexpr scene::AffineTransform kClosedPose{.Elements = {0, 2, 0, 0, -3, 0, 0, 0, 0, 0, 4, 0, 4, 5, 6, 1}};
constexpr scene::AffineTransform kLeftPose{.Elements = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -4, 2, 0, 1}};
constexpr std::size_t kYTranslation = 13;
constexpr std::size_t kXTranslation = 12;

struct DoorFixtureOptions
{
    std::string_view Travel{"2"};
    std::string_view Speed{"1"};
    bool IncludeLeftDoor{};
};

class DoorView final
{
public:
    DoorView(module::ScopeAccess<ecs::World> access, scene::EntityRef target) noexcept
        : Access(std::move(access))
        , Target(target)
    {
    }

    [[nodiscard]] static Status Start(std::string_view /*project*/, std::string_view /*scene*/) noexcept { return {}; }
    static void Stop() noexcept {}

    [[nodiscard]] Result<app::LoopControl> Frame(app::GraphicsContext& /*graphics*/) noexcept
    {
        const auto world = Access.TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        const auto pose = (*world)->Scenes().WorldTransform(Target);
        if (!pose)
        {
            return std::unexpected(pose.error());
        }
        Observed = *pose;
        return app::LoopControl::kContinue;
    }

    [[nodiscard]] const scene::AffineTransform& Pose() const noexcept { return Observed; }

private:
    scene::AffineTransform Observed;
    module::ScopeAccess<ecs::World> Access;
    scene::EntityRef Target;
};

class DoorSimulation : public testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(Host.Start(
            engine::HostStartupConfig{
                .AdditionalResidentQueries = kQueries,
                .ResidentBindings = {},
                .Modules = {},
                .ModuleBindings = {},
                .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
            },
            Report));
    }

    void TearDown() override
    {
        if (Context.IsValid())
        {
            Close();
        }
        EXPECT_TRUE(Host.BeginShutdown(Report));
        EXPECT_TRUE(Host.TryFinishShutdown(Report));
    }

    void Open(std::string name, DoorFixtureOptions options = {})
    {
        ASSERT_NO_FATAL_FAILURE(Input.Open(Host));
        const auto context = Host.CreateContext(Report);
        ASSERT_TRUE(context);
        Context = *context;
        const auto scope = Host.CreateWorld(Context, Report);
        ASSERT_TRUE(scope);
        const auto access = ecs::AcquireWorld(Host, *scope);
        ASSERT_TRUE(access);
        Access = *access;
        const auto world = Access.TryBorrow();
        ASSERT_TRUE(world);
        ASSERT_TRUE(PrepareDoorWorld(**world));

        auto& graph = (*world)->Scenes();
        std::vector<scene::NodeRecipe> nodes{
            {
                .Key = kLeft,
                .SourceAsset = kAsset,
                .Name = "Left",
                .Parent = {},
                .Components = {Spatial("[1,0,0,0,0,1,0,0,0,0,1,0,-4,2,0,1]")},
            },
            {
                .Key = kRight,
                .SourceAsset = kAsset,
                .Name = std::move(name),
                .Parent = {},
                .Components = {Spatial("[0,2,0,0,-3,0,0,0,0,0,4,0,4,5,6,1]"), DoorComponent(options)},
            },
        };
        if (options.IncludeLeftDoor)
        {
            nodes.front().Components.push_back(DoorComponent(options));
            nodes.push_back({
                .Key = kBlocker,
                .SourceAsset = kAsset,
                .Name = "Blocked write",
                .Parent = kRight,
                .Components = {Spatial("[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]")},
            });
        }
        const auto loaded = graph.CommitAtSafePoint(scene::LoadScene{
            .Recipe = {.Placement = {}, .Asset = kAsset, .Anchor = {}, .Nodes = std::move(nodes)},
            .Bindings = {},
            .Instances = {},
        });
        ASSERT_TRUE(loaded);
        ASSERT_TRUE(loaded->Instance);
        // NOLINTBEGIN(bugprone-unchecked-optional-access) ASSERT_TRUE 已验证加载结果与实例。
        const auto left = graph.Find(*loaded->Instance, kLeft);
        const auto right = graph.Find(*loaded->Instance, kRight);
        if (options.IncludeLeftDoor)
        {
            const auto blocker = graph.Find(*loaded->Instance, kBlocker);
            ASSERT_TRUE(blocker);
            Blocker = *blocker;
        }
        // NOLINTEND(bugprone-unchecked-optional-access)
        ASSERT_TRUE(left);
        ASSERT_TRUE(right);
        Left = *left;
        Right = *right;
    }

    void Close()
    {
        ASSERT_TRUE(Host.BeginCloseScope(Context, Report));
        ASSERT_TRUE(Host.TryFinishCloseScope(Context, Report));
        Input.Close();
        Context = {};
    }

    void Tick(std::span<const input::KeyEvent> transitions = {})
    {
        const auto result = Advance(kStep, transitions);
        ASSERT_TRUE(result);
        EXPECT_TRUE(*result);
    }

    [[nodiscard]] Result<bool> Advance(double seconds, std::span<const input::KeyEvent> transitions = {})
    {
        const auto world = Access.TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        for (const auto& event : transitions)
        {
            if (auto sent = Input.Submit(event); !sent)
            {
                return std::unexpected(sent.error());
            }
        }
        return app::AdvanceInputSimulation(**world, seconds, Input.System, Input.Context);
    }

    [[nodiscard]] DoorInput& Controls() noexcept { return Input; }
    void ObservePresses(unsigned& count)
    {
        const auto world = Access.TryBorrow();
        ASSERT_TRUE(world);
        auto* const owner = std::addressof(**world);
        owner->Native().system<>("Pressed").run(
            [owner, &count](flecs::iter& /*iter*/)
            {
                const auto snapshot = app::ReadSimulationInput(*owner);
                if (snapshot && snapshot->Actions)
                {
                    count = snapshot->Actions->PressCount(kInteract);
                }
            });
    }
    void QueueFailureBeforeDoors()
    {
        const auto world = Access.TryBorrow();
        ASSERT_TRUE(world);
        FailNextWrite = true;
        auto* const owner = std::addressof(**world);
        owner->Native()
            .system<>("QueueBadPose")
            .kind(flecs::PreUpdate)
            .run(
                [this, owner](flecs::iter& /*iter*/)
                {
                    if (std::exchange(FailNextWrite, false))
                    {
                        scene::AffineTransform pose;
                        // 局部矩阵有限。父节点将偏移缩放两倍，世界矩阵求值失败。
                        pose.Elements.at(kXTranslation) = 1e308;
                        EXPECT_TRUE(pose.IsValid());
                        EXPECT_TRUE(app::QueueLocalTransform(*owner, Blocker, pose));
                    }
                });
    }

    [[nodiscard]] Result<scene::AffineTransform> Pose(scene::EntityRef entity)
    {
        const auto world = Access.TryBorrow();
        if (!world)
        {
            return std::unexpected(world.error());
        }
        return (*world)->Scenes().WorldTransform(entity);
    }

    void ExpectDoor(double travelled, double leftTravelled = 0.0)
    {
        auto expected = kClosedPose;
        expected.Elements.at(kYTranslation) += 2.0 * travelled;
        EXPECT_EQ(Pose(Right), expected);
        auto left = kLeftPose;
        left.Elements.at(kXTranslation) += leftTravelled;
        EXPECT_EQ(Pose(Left), left);
    }

    void DrawBothViews()
    {
        const auto access = renderer::AcquireRenderer(Host);
        ASSERT_TRUE(access);
        const auto session = access->TryBorrow();
        ASSERT_TRUE(session);
        auto view = std::make_unique<DoorView>(Access, Right);
        const auto* observed = view.get();
        app::GameEntry entry(std::move(view));
        app::detail::GraphicsApplication graphics(**session, renderer::RendererOpenDesc{});
        const app::detail::Drawable drawable{.Surface = renderer::NativeSurface{renderer::NativeSurfaceHandle{}},
                                             .Size = {}};
        ASSERT_EQ(graphics.Frame(entry, drawable), app::LoopControl::kContinue);
        const auto firstDraw = observed->Pose();
        ASSERT_EQ(graphics.Frame(entry, drawable), app::LoopControl::kContinue);
        EXPECT_EQ(firstDraw, observed->Pose());
        EXPECT_EQ(Pose(Right), firstDraw);
    }

    [[nodiscard]] scene::EntityRef DoorReference() const noexcept { return Right; }

private:
    static scene::ComponentRecipe DoorComponent(DoorFixtureOptions options)
    {
        return {
            .Id = kDoorComponent,
            .Fields =
                {
                    {.Id = kDoorTravelField, .Type = kDoorScalarType, .Data = std::string{options.Travel}},
                    {.Id = kDoorSpeedField, .Type = kDoorScalarType, .Data = std::string{options.Speed}},
                },
        };
    }

    static scene::ComponentRecipe Spatial(std::string matrix)
    {
        return {
            .Id = scene::kSceneSpatialComponent,
            .Fields = {{.Id = scene::kSceneLocalTransformField,
                        .Type = scene::kSceneAffineType,
                        .Data = std::move(matrix)}},
        };
    }

    engine::EngineHost Host;
    DoorInput Input;
    engine::HostOperationReport Report;
    module::ScopeHandle Context;
    module::ScopeAccess<ecs::World> Access;
    scene::EntityRef Left;
    scene::EntityRef Right;
    scene::EntityRef Blocker;
    bool FailNextWrite{};
};

TEST_F(DoorSimulation, ReverseFromCurrentPose)
{
    ASSERT_NO_FATAL_FAILURE(Open("SlidingDoor"));
    ExpectDoor(0.0);
    Tick(std::array{kPress, kPress});
    ExpectDoor(0.25);
    Tick(std::array{kPress});
    ExpectDoor(0.5);
    Tick(std::array{kRelease});
    ExpectDoor(0.75);
    Tick(std::array{kPress});
    ExpectDoor(0.5);
    Tick();
    ExpectDoor(0.25);
    Tick();
    Tick();
    ExpectDoor(0.0);

    // 同一步的两个完整按键必须依序处理，结果仍然是关门。
    Tick(std::array{kRelease, kPress, kRelease, kPress, kRelease});
    ExpectDoor(0.0);
    Tick(std::array{kPress, kRelease});
    for (int step = 0; step < 10; ++step)
    {
        Tick();
    }
    ExpectDoor(2.0);
}

TEST_F(DoorSimulation, MultiplePresses)
{
    ASSERT_NO_FATAL_FAILURE(Open("SlidingDoor"));
    unsigned presses{};
    ASSERT_NO_FATAL_FAILURE(ObservePresses(presses));
    const auto before = Pose(DoorReference());
    ASSERT_TRUE(before);
    Tick(std::array{kPress, kRelease, kPress});
    EXPECT_EQ(presses, 2U);
    const auto after = Pose(DoorReference());
    EXPECT_EQ(after, before);
    auto repeated = kPress;
    repeated.Repeat = true;
    Tick(std::array{repeated});
    EXPECT_EQ(presses, 0U);
    ASSERT_TRUE(Controls().System.SetFocus(std::nullopt));
    Tick();
    EXPECT_EQ(presses, 0U);
    ASSERT_TRUE(Controls().System.SetFocus(Controls().Context));
    Tick(std::array{kRelease});
    ExpectDoor(0.0);
    ASSERT_TRUE(Controls().Submit(
        input::DeviceConnectedEvent{.Sample = {.Kind = input::DeviceKind::kGamepad, .Name = "Pad", .Controls = {}}},
        2));
    for (const bool down : {true, false})
    {
        ASSERT_TRUE(
            Controls().Submit(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth, .Down = down}, 2));
    }
    Tick();
    EXPECT_EQ(presses, 1U);
    ExpectDoor(0.25);
    const auto touch = [&](unsigned contact, input::TouchPhase phase)
    { return Controls().Submit(input::TouchEvent{.Contact = contact, .Phase = phase, .Position = {}}, 3); };
    ASSERT_TRUE(touch(1, input::TouchPhase::kStart));
    ASSERT_TRUE(touch(2, input::TouchPhase::kStart));
    Tick();
    EXPECT_EQ(presses, 1U);
    ExpectDoor(0.0);
    ASSERT_TRUE(touch(1, input::TouchPhase::kEnd));
    ASSERT_TRUE(touch(2, input::TouchPhase::kEnd));
    Tick();
    EXPECT_EQ(presses, 0U);
    ASSERT_TRUE(touch(3, input::TouchPhase::kStart));
    Tick();
    EXPECT_EQ(presses, 1U);
    ExpectDoor(0.25);
    ASSERT_TRUE(touch(3, input::TouchPhase::kCancel));
    Tick();
    EXPECT_EQ(presses, 0U);
    ExpectDoor(0.5);
}

TEST_F(DoorSimulation, RenameAndRestart)
{
    ASSERT_NO_FATAL_FAILURE(Open("SlidingDoor"));
    const auto firstPlayBegin = Pose(DoorReference());
    ASSERT_TRUE(firstPlayBegin);
    Tick(std::array{kPress});
    ExpectDoor(0.25);
    const auto retired = DoorReference();
    ASSERT_NO_FATAL_FAILURE(Close());

    ASSERT_NO_FATAL_FAILURE(Open("Renamed"));
    const auto secondPlayBegin = Pose(DoorReference());
    EXPECT_EQ(firstPlayBegin, secondPlayBegin);
    EXPECT_FALSE(Pose(retired));
    // 同一宿主保留物理按住状态，新会话必须等释放再按下。
    Tick(std::array{kPress});
    ExpectDoor(0.0);
    Tick(std::array{kRelease, kPress});
    ExpectDoor(0.25);
}

TEST_F(DoorSimulation, DrawTwice)
{
    ASSERT_NO_FATAL_FAILURE(Open("SlidingDoor"));
    Tick(std::array{kPress});
    ASSERT_NO_FATAL_FAILURE(DrawBothViews());
    ExpectDoor(0.25);
    Tick();
    ExpectDoor(0.5);
}

TEST_F(DoorSimulation, FailedPoseCanRetryAndReverse)
{
    ASSERT_NO_FATAL_FAILURE(Open("Overflowing door", {.Travel = "1e308", .Speed = "1e308"}));
    const auto first = Advance(1.0, std::array{kPress, kRelease});
    ASSERT_FALSE(first);
    EXPECT_EQ(first.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    ExpectDoor(0.0);
    const auto retry = Advance(1.0);
    EXPECT_FALSE(retry);
    if (!retry)
    {
        EXPECT_EQ(retry.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    }
    ExpectDoor(0.0);

    Tick();
    ExpectDoor(2.5e307);
    ASSERT_EQ(Advance(0.125, std::array{kPress}), true);
    ExpectDoor(1.25e307);
    Tick();
    ExpectDoor(0.0);
}

TEST_F(DoorSimulation, FailedEarlierWriteLeavesBothDoorsAtCommittedProgress)
{
    ASSERT_NO_FATAL_FAILURE(Open("Second door", {.IncludeLeftDoor = true}));
    ASSERT_NO_FATAL_FAILURE(QueueFailureBeforeDoors());
    const auto blocked = Advance(kStep, std::array{kPress, kRelease});
    ASSERT_FALSE(blocked);
    EXPECT_EQ(blocked.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidSceneTransform));
    ExpectDoor(0.0);

    Tick();
    ExpectDoor(0.25, 0.25);
    Tick(std::array{kPress});
    ExpectDoor(0.0);
}
} // namespace
} // namespace pg::project::OriginGame
