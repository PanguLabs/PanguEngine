#include "Fixtures/Docking/DockingComparison.h"
#include "Fixtures/Docking/DockingProject.h"
#include "Fixtures/Docking/DockingSnapshot.h"

#include <EcsError.h>
#include <EcsModule.h>
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <ModuleIdentity.h>
#include <RegistrationContext.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <SceneWorkspace.h>
#include <SceneWorldPreparation.h>
#include <WorldAccess.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pg::scene::test
{
namespace
{
constexpr module::ModuleId kDockingModule{.Bytes = {std::byte{0x90}}};

const module::ModuleDefinition* QueryDockingModule() noexcept
{
    static constexpr std::array kDependencies{
        module::ModuleDependency{.Id = ecs::kEcsModuleId, .Version = {.Major = 1}},
    };
    static constexpr module::ModuleDefinition kDefinition{
        .Descriptor =
            {
                .Id = kDockingModule,
                .Version = {.Major = 1},
                .Dependencies = kDependencies,
                .DisplayName = "Docking fixture",
                .BuildIdentity = {},
            },
        .RegisterModule = [](module::RegistrationContext& registration) noexcept
        { return DeclareSceneWorldPreparation(registration, {.Prepare = PrepareDocking, .Bind = BindDocking}); },
    };
    return &kDefinition;
}

[[nodiscard]] std::string ReadBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

// NOLINTBEGIN(bugprone-unchecked-optional-access) ASSERT_TRUE 验证后才读取。
TEST(ProjectScene, PackagedGameMatchesHeadlessWorldAndEditor)
{
    const auto cookedGameValues = ReadBytes("../Game/Docking.snapshot");
    ASSERT_FALSE(cookedGameValues.empty());
    EXPECT_EQ(std::ranges::count(cookedGameValues, '\n'), 7);
    EXPECT_TRUE(cookedGameValues.contains("nullable=- required=/110/210/301"));
    EXPECT_TRUE(
        cookedGameValues.contains("mesh=00000000000000000000000000004000 material=00000000000000000000000000006001"));
    EXPECT_TRUE(
        cookedGameValues.contains("mesh=00000000000000000000000000004000 material=00000000000000000000000000006000"));
    EXPECT_TRUE(cookedGameValues.contains("dock-control=live"));

    editor::EditorAssetIndex index;
    auto schema = DecodeProjectSceneSchema(ReadBytes("Assets/Scenes/Project.schema"));
    ASSERT_TRUE(schema);
    editor::SceneWorkspace workspace(std::move(*schema));
    ASSERT_NO_FATAL_FAILURE(RegisterDocking(workspace, index));
    const auto composed = workspace.Preview(kDockAsset);
    ASSERT_TRUE(composed.Issues.empty());
    SceneRecipe recipe;
    ASSERT_NO_FATAL_FAILURE(ReadDockingRecipe(ReadBytes("Docking.recipe"), recipe));
    ASSERT_EQ(recipe, composed.Recipe);
    engine::EngineHost host;
    engine::HostOperationReport report;
    const std::array queries{ecs::QueryEcsModule, QueryDockingModule};
    const engine::HostStartupConfig startup{
        .AdditionalResidentQueries = queries,
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    ASSERT_TRUE(host.Start(startup, report));
    const auto context = host.CreateContext(report);
    ASSERT_TRUE(context);
    const auto scope = host.CreateWorld(*context, report);
    ASSERT_TRUE(scope);
    const auto access = ecs::AcquireWorld(host, *scope);
    ASSERT_TRUE(access);
    ASSERT_TRUE(PrepareSceneWorld(host, kDockingModule, *scope));
    const auto bindings = ResolveSceneBindings(host, kDockingModule, *scope, recipe);
    ASSERT_TRUE(bindings);

    SceneReport contentReport;
    {
        const auto world = access->TryBorrow();
        ASSERT_TRUE(world);
        BindDockingComponents(**world);
        auto& graph = (*world)->Scenes();
        std::vector<InstanceBinding> instances;
        EXPECT_FALSE(LoadSceneRecipe(graph, recipe, instances, contentReport));
        ASSERT_EQ(contentReport.Issues.size(), 1U);
        EXPECT_EQ(contentReport.Issues.front().Reason, ContentIssueReason::kUnresolvedReference);
        EXPECT_EQ(contentReport.Issues.front().Path, "dock-control");
        for (const bool unknown : {false, true})
        {
            ASSERT_FALSE(bindings->empty());
            auto invalid = *bindings;
            auto extra = invalid.front();
            if (unknown)
            {
                extra.Placement.push_back(PlacementId{.Low = 0xd13});
            }
            invalid.push_back(std::move(extra));
            const auto loaded = LoadSceneRecipe(graph, recipe, instances, contentReport, invalid);
            ASSERT_FALSE(loaded);
            EXPECT_EQ(loaded.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
            EXPECT_EQ(contentReport.Placements, invalid.back().Placement);
            EXPECT_TRUE(instances.empty());
        }
        ASSERT_TRUE(LoadSceneRecipe(graph, recipe, instances, contentReport, *bindings));
        ASSERT_EQ(instances.size(), 1U);
        const auto headlessWorldValues =
            ReadDockingSnapshot(**world, [&](const auto& key) { return graph.Find(instances.front().Instance, key); });
        ASSERT_TRUE(headlessWorldValues);
        EXPECT_EQ(*headlessWorldValues, cookedGameValues);
    }
    ASSERT_TRUE(host.BeginCloseScope(*context, report));
    ASSERT_TRUE(host.TryFinishCloseScope(*context, report));

    editor::ScenePlaySession editor;
    ASSERT_TRUE(editor.OpenPreview(host, workspace, kDockAsset, contentReport, kDockingModule));
    ASSERT_TRUE(contentReport.Issues.empty());
    ASSERT_TRUE(editor.RequestPlay());
    ASSERT_TRUE(editor.PumpPlay(contentReport));
    const ResolvedTarget dock{.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 0x101}}};
    const auto previewDock = editor.FindPreview(dock);
    const auto playDock = editor.FindPlay(dock);
    ASSERT_TRUE(previewDock);
    ASSERT_TRUE(playDock);
    EXPECT_NE(previewDock->World, playDock->World);
    for (const bool play : {false, true})
    {
        const auto world = (play ? editor.PlayWorld() : editor.PreviewWorld()).TryBorrow();
        ASSERT_TRUE(world);
        BindDockingComponents(**world);
        const auto editorValues =
            ReadDockingSnapshot(**world,
                                [&](const auto& key)
                                {
                                    const ResolvedTarget target{.Instance = {}, .Object = key};
                                    return play ? editor.FindPlay(target) : editor.FindPreview(target);
                                });
        ASSERT_TRUE(editorValues);
        EXPECT_EQ(*editorValues, cookedGameValues);
    }
    const auto targetOf = [&](bool play) -> std::optional<EntityRef>
    {
        const auto world = (play ? editor.PlayWorld() : editor.PreviewWorld()).TryBorrow();
        if (!world)
        {
            return std::nullopt;
        }
        const auto entity = (*world)->Scenes().Resolve(play ? *playDock : *previewDock);
        const auto* control = entity ? entity->try_get<DockControl>() : nullptr;
        return control == nullptr ? std::nullopt : control->Target;
    };
    const auto previewTarget = targetOf(false);
    const auto playTarget = targetOf(true);
    ASSERT_TRUE(previewTarget);
    ASSERT_TRUE(playTarget);
    EXPECT_NE(previewTarget->World, playTarget->World);
    ASSERT_TRUE(workspace.Apply(
        {.Document = kDockAsset,
         .Operations = {
             {.Document = kDockAsset,
              .Change = editor::RewriteReference{
                  .Key = {.Object = dock.Object, .Component = kDockControlComponent, .Field = kDockControlField},
                  .Value = {
                      .Kind = ReferenceKind::kExternal, .Target = {}, .ExternalBinding = "dock-control-alt"}}}}}));
    ASSERT_TRUE(editor.PreviewReport().Issues.empty());
    const auto changedTarget = targetOf(false);
    ASSERT_TRUE(changedTarget);
    EXPECT_NE(changedTarget, previewTarget);
    EXPECT_EQ(targetOf(true), playTarget);
    ASSERT_TRUE(workspace.Undo());
    ASSERT_TRUE(editor.PreviewReport().Issues.empty());
    EXPECT_EQ(targetOf(false), previewTarget);

    {
        const auto world = editor.PreviewWorld().TryBorrow();
        ASSERT_TRUE(world);
        auto& targets = (*world)->Native().get_mut<DockControlTargets>();
        const auto local = targets.Instance;
        targets.Instance.World = playDock->World;
        const auto rejected = editor.RefreshPreview(contentReport);
        targets.Instance = local;
        ASSERT_FALSE(rejected);
        EXPECT_EQ(rejected.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
    }
    EXPECT_EQ(targetOf(false), previewTarget);
    for (const auto fault : {DockControlTargets::GroupFault::kDuplicate, DockControlTargets::GroupFault::kUnknown})
    {
        const auto world = editor.PreviewWorld().TryBorrow();
        ASSERT_TRUE(world);
        auto& targets = (*world)->Native().get_mut<DockControlTargets>();
        targets.Fault = fault;
        const auto rejected = editor.RefreshPreview(contentReport);
        targets.Fault = DockControlTargets::GroupFault::kNone;
        EXPECT_FALSE(rejected);
        if (!rejected)
        {
            EXPECT_EQ(rejected.error(), ecs::MakeEcsError(ecs::EcsError::kInvalidSceneBinding));
        }
        EXPECT_EQ(targetOf(false), previewTarget);
    }
    ASSERT_TRUE(editor.ClosePreview(report));
    ASSERT_TRUE(host.BeginShutdown(report));
    ASSERT_TRUE(host.TryFinishShutdown(report));
}
// NOLINTEND(bugprone-unchecked-optional-access)
} // namespace
} // namespace pg::scene::test
