#pragma once
#include "../Input/InputFixture.h"
#include "DesktopInput.h"
#include "EditorProjectFixture.h"
#include "PlayInput.h"
#include "SceneEditor.h"
#include <ActionSet.h>
#include <EcsModule.h>
#include <EditorAssetAccess.h>
#include <EditorAssetIndex.h>
#include <EditorPlay.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <InputAction.h>
#include <InputEvent.h>
#include <InputModule.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <Window.h>
#include <WindowRequests.h>
#include <WindowTypes.h>
#include <World.h>
#include <WorldInput.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <flecs.h> // IWYU pragma: keep
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <string_view>

namespace pg::asset_tools::test
{
class Access final : public editor::EditorAssetAccess
{
public:
    std::map<ProductId, editor::ProductState> States;
    asset::AssetStats Stats;
    [[nodiscard]] pg::Result<asset::UpdateReport> Accept(const editor::PreviewResult& /*result*/,
                                                         asset::UpdateReason /*reason*/) override
    {
        return asset::UpdateReport{};
    }
    [[nodiscard]] pg::Status Close() override { return {}; }
    [[nodiscard]] asset::AssetStats Inspect() const override { return Stats; }
    [[nodiscard]] editor::ProductState Check(ProductId product, std::string_view hash) const override
    {
        if (!States.contains(product))
        {
            return {};
        }
        auto result = States.at(product);
        result.Accepted = result.Accepted && (hash.empty() || result.InputHash == hash);
        return result;
    }
};

} // namespace pg::asset_tools::test
namespace pg::input::test::play_fixture
{
using namespace scene;
using namespace std::chrono_literals;
inline constexpr AssetId kRoot{.Low = 1};
inline const module::ModuleDefinition* QueryPlayGame() noexcept
{
    static constexpr std::array kDependencies{module::ModuleDependency{.Id = kInputModuleId, .Version = {.Major = 1}}};
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xab}}},
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "PlayInput",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept -> Status
        {
            const std::array actions{Describe(kInteract)};
            return DeclareActionSet(registration, {.Bytes = {std::byte{1}}}, actions);
        },
    };
    return &kDefinition;
}
struct Driver final : app::detail::WindowDriver
{
    Status Apply(std::uint64_t /*token*/, const window::Control& /*control*/) override { return {}; }
    [[nodiscard]] window::Metrics Current() const noexcept override { return {.Id = 1, .Focused = true}; }
    [[nodiscard]] window::Capabilities Supported() const noexcept override { return {.Capture = true}; }
};
struct PlayInput : testing::Test
{
    engine::EngineHost Host;
    engine::HostOperationReport Operation;
    Driver Native;
    app::detail::DesktopInput Desktop;
    asset_tools::test::Access Access;
    editor::EditorAssetIndex Index;
    editor::EditorProject Project{};
    editor::SceneWorkspace Workspace{BuiltinSceneSchema()};
    editor::ScenePlaySession Session;
    SceneReport Report;
    editor::EditorPlay::Clock::time_point Now;
    editor::PlayInput Play{Host, Desktop, Project};
    void Write(std::string_view name, std::string_view key, std::string_view action = "game.interact") const
    {
        std::ofstream file(Project.Directory / "Assets" / name);
        const std::string_view id = name == "door.input" ? "3000" : "3001";
        file << R"({"version":2,"asset":"0000000000000000000000000000)" << id
             << R"(","block":false,"bindings":[{"action":")" << action
             << R"(","type":"Digital","behavior":"State","device":"Keyboard","control":"Keyboard.)" << key
             << R"(","consume":true}]})";
        file.close();
        ASSERT_TRUE(file);
    }

protected:
    void SetUp() override
    {
        const std::array queries{ecs::QueryEcsModule, QueryInputModule, QueryPlayGame};
        engine::HostStartupConfig config{};
        config.AdditionalResidentQueries = queries;
        config.Logging.Enabled = log::OutputMask::kNone;
        config.Logging.Required = log::OutputMask::kNone;
        ASSERT_TRUE(Host.Start(config, Operation));
        ASSERT_TRUE(Play.BindDriver(Native));
        Project.AssetAccess = &Access;
        Project.Directory = std::filesystem::current_path() / "PlayInputProject" /
                            testing::UnitTest::GetInstance()->current_test_info()->name();
        std::filesystem::create_directories(Project.Directory / "Assets");
        Write("door.input", "E");
        Write("extra.input", "F");
        const auto file = Project.Directory / "Assets/test.scene";
        std::ofstream(file)
            << R"({"version":2,"kind":"scene","asset":"00000000000000000000000000000001","nodes":[{"id":"00000000000000000000000000000002","name":"Door","parent":null,"components":[]}],"placements":[],"overrides":[]})";
        ASSERT_NO_FATAL_FAILURE(editor::test::PrepareEditorProject(Index, Project.Directory, true));
        Workspace.BindAuthorIndex(Index);
        ASSERT_TRUE(Workspace.Register(kRoot, file, DocumentKind::kScene));
    }
    void TearDown() override
    {
        Play.RequestStop();
        EXPECT_TRUE(Play.FinishStop(Session, Operation));
        EXPECT_TRUE(Session.ClosePreview(Operation));
        EXPECT_TRUE(Host.BeginShutdown(Operation));
        EXPECT_TRUE(Host.TryFinishShutdown(Operation));
    }
    void Send(PhysicalKey key, bool down)
    {
        ASSERT_TRUE(Desktop.Dispatch(Event{.Timestamp = {},
                                           .DeviceId = 1,
                                           .WindowId = 1,
                                           .Payload = KeyEvent{.Physical = key, .Logical = {}, .Down = down}},
                                     Play.Context()));
    }
    void CheckStep(unsigned presses, bool held, editor::ScenePlaySession* active = nullptr)
    {
        auto& session = active != nullptr ? *active : Session;
        const auto world = session.PlayWorld().TryBorrow();
        ASSERT_TRUE(world);
        unsigned calls{};
        const auto observer = (*world)
                                  ->Native()
                                  .system()
                                  // NOLINTBEGIN(misc-include-cleaner) flecs.h 未标注 OnUpdate 和 iter 的重导出。
                                  .kind(flecs::OnUpdate)
                                  .run(
                                      [&](flecs::iter&)
                                      {
                                          // NOLINTEND(misc-include-cleaner)
                                          ++calls;
                                          const auto step = app::ReadSimulationInput(**world);
                                          ASSERT_TRUE(step && step->Actions);
                                          const auto& current = step->Actions.value();
                                          EXPECT_EQ(current.PressCount(kInteract), presses);
                                          EXPECT_EQ(current.Held(kInteract), held);
                                      });
        const auto result = Play.Step(session, Now += 16ms);
        observer.destruct();
        EXPECT_TRUE(result && *result);
        EXPECT_EQ(calls, 1U);
    }
};
} // namespace pg::input::test::play_fixture
