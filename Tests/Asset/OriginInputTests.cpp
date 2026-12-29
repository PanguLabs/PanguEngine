#include "Deployment/Entry.h"
#include "ProjectHost.h"
#include "ProjectSelection.h"
#include "StageStartup.h"
#include <ActionSet.h>
#include <ApplicationModule.h>
#include <AssetBudget.h>
#include <AssetManager.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <HostAssets.h>
#include <InputAction.h>
#include <InputAssets.h>
#include <InputContext.h>
#include <InputEvent.h>
#include <InputManifest.h>
#include <InputMapping.h>
#include <InputModule.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <ModuleDescriptor.h>
#include <RegistrationContext.h>
#include <RendererModule.h>
#include <Result.h>
#include <array>
#include <cstddef>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::project::test
{
namespace
{
constexpr input::Action<bool, input::Behavior::kState> kInteract{"OriginGame.Interact"};
unsigned& ObservationCount()
{
    static thread_local unsigned count{};
    return count;
}

Status RegisterActions(module::RegistrationContext& registration) noexcept
{
    if (auto result = app::DeclareHostAssetObserver(registration,
                                                    [](const app::HostAssetObservation& value) noexcept
                                                    {
                                                        ++ObservationCount();
                                                        EXPECT_NE(value.Opened.Domain, 0U);
                                                        EXPECT_NE(value.Opened.InitialBatch, 0U);
                                                        EXPECT_EQ(value.Opened.PhysicalReads, 0U);
                                                        EXPECT_EQ(value.Loaded.PhysicalReads, 2U);
                                                        EXPECT_EQ(value.Loaded.External, 2U);
                                                        EXPECT_EQ(value.Draining.External, 0U);
                                                        EXPECT_EQ(value.Draining.Decodes, 2U);
                                                        EXPECT_EQ(value.Closed.Domain, value.Opened.Domain);
                                                        EXPECT_EQ(value.Closed.InitialBatch, value.Opened.InitialBatch);
                                                        EXPECT_EQ(value.Closed.ResidentBytes, 0U);
                                                        EXPECT_TRUE(value.Closed.Holders.empty());
                                                        testing::Test::RecordProperty(
                                                            "peakBytes", std::to_string(value.Closed.PeakBytes));
                                                    });
        !result)
    {
        return result;
    }
    const std::array actions{Describe(kInteract)};
    return input::DeclareActionSet(registration, {.Bytes = {std::byte{1}}}, actions);
}
const module::ModuleDefinition* QueryActions() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = input::kInputModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = {.Bytes = {std::byte{0xa1}}},
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "OriginInput",
                .BuildIdentity = {},
            },
        .RegisterModule = RegisterActions,
    };
    return &kDefinition;
}

TEST(AssetOrigin, Interact)
{
    const DeploymentRequest request{
        .Identity = {.ProjectId = "a7820e5409314f2b92de6f077a2e18c3", .Target = "windows-x64-debug"},
        .Entry = "current.json",
    };
    std::string diagnostic;
    auto view = OpenStageView("Published", request, deployment::Layout::kBundle, diagnostic);
    ASSERT_TRUE(view) << diagnostic;
    const auto& startup = view->Entry.Startup;
    ASSERT_EQ(startup.Mappings.size(), 1U);
    ASSERT_EQ(startup.InitialMappings.size(), 1U);
    EXPECT_EQ(startup.InitialMappings.front().Priority, 0);
    const input::InputManifest manifest{
        .Mappings = {{.Id = startup.Mappings.front(), .Path = "Input/Gameplay.input.json"}},
        .InitialMappings = startup.InitialMappings,
    };
    const auto author = input::LoadSources(
        manifest,
        [](std::string_view name) -> Result<std::vector<std::byte>>
        {
            std::ifstream file{std::string{PG_ORIGIN_ASSETS} + "/" + std::string{name}, std::ios::binary};
            const std::string text{std::istreambuf_iterator<char>{file}, {}};
            const auto bytes = std::as_bytes(std::span{text});
            return std::vector<std::byte>{bytes.begin(), bytes.end()};
        },
        diagnostic);
    ASSERT_TRUE(author) << diagnostic;
    const auto queries = StageQueries(std::array{
        ecs::QueryEcsModule,
        input::QueryInputModule,
        renderer::QueryRendererModule,
        app::QueryApplicationModule,
        QueryActions,
    });
    engine::EngineHost host;
    ObservationCount() = 0;
    ASSERT_TRUE(StartProjectHost(host, {}, queries));
    {
        auto stage = StartStageSession(host, std::move(*view), "Scenes/origin.scene.json", "Published", diagnostic);
        ASSERT_TRUE(stage) << diagnostic;
        const auto& cooked = stage->Loaded.Mappings;
        ASSERT_TRUE(stage->Loaded.Recipe);
        ASSERT_EQ(cooked.Mappings.size(), 1U);
        ASSERT_EQ(cooked.Mappings.front().Bindings.size(), 3U);
        const auto& originAction = cooked.Mappings.front().Bindings.front().Action.Key;
        EXPECT_EQ(originAction, "OriginGame.Interact");
        auto& assets = *stage->Assets;
        auto again = LoadStageStartup(assets, stage->View->Entry.Startup, "/Game/Scenes/origin.scene", diagnostic);
        ASSERT_TRUE(again && again->Recipe) << diagnostic;
        auto missing = LoadStageStartup(assets, stage->View->Entry.Startup, "unknown", diagnostic);
        ASSERT_TRUE(missing && !missing->Recipe) << diagnostic;
        EXPECT_EQ(assets.Manager().Inspect().Decodes, 2U);
        input::InputSystem left;
        input::InputSystem right;
        auto a = input::OpenSession(host, left, author->Mappings, author->InitialMappings);
        auto b = input::OpenSession(host, right, cooked.Mappings, cooked.InitialMappings);
        ASSERT_TRUE(a && b);
        ASSERT_TRUE(left.SetFocus(a->Context()));
        ASSERT_TRUE(right.SetFocus(b->Context()));
        for (const bool down : {true, false})
        {
            const input::Event event{
                .Timestamp = {},
                .DeviceId = 1,
                .WindowId = 4,
                .Payload = input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = down},
            };
            ASSERT_TRUE(left.Submit(event, a->Context()));
            ASSERT_TRUE(right.Submit(event, b->Context()));
            const auto x = left.BeginStep(a->Context());
            const auto y = right.BeginStep(b->Context());
            ASSERT_TRUE(x && y);
            EXPECT_EQ(x->Held(kInteract), down);
            EXPECT_EQ(y->Held(kInteract), down);
            EXPECT_EQ(x->PressCount(kInteract), y->PressCount(kInteract));
            ASSERT_EQ(x->Changes().size(), 1U);
            ASSERT_EQ(y->Changes().size(), 1U);
            const auto& expected = x->Changes().front();
            const auto& actual = y->Changes().front();
            EXPECT_EQ(actual.Key, kInteract.Key);
            EXPECT_EQ(actual.Key, expected.Key);
            EXPECT_EQ(actual.Kind, expected.Kind);
            EXPECT_EQ(actual.Reason, expected.Reason);
            EXPECT_EQ(actual.Value, expected.Value);
            ASSERT_TRUE(left.EndStep(a->Context()));
            ASSERT_TRUE(right.EndStep(b->Context()));
        }
    }
    ASSERT_TRUE(CloseProjectHost(host));
    EXPECT_EQ(ObservationCount(), 1U);
}
} // namespace
} // namespace pg::project::test
