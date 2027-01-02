#include "Affected/Graph.h"
#include "Affected/Selection.h"

#include "TestWorkspace.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::build::affected
{
namespace
{
namespace fs = std::filesystem;

class GraphRead : public testing::Test
{
protected:
    void SetUp() override
    {
        const auto* info = testing::UnitTest::GetInstance()->current_test_info();
        const auto workspace =
            pg::test::CreateTestWorkspace(fs::current_path(), std::string{"GraphRead/"} + info->name());
        ASSERT_TRUE(workspace.has_value());
        Root = *workspace;
        const auto root = Root.generic_u8string();
        RootText.assign(root.begin(), root.end());
        Identity =
            R"("version":1,"runId":"fixture","config":"Release","platform":"windows","kind":"Editor","linkMode":"Modular","toolPath":")" +
            RootText + R"(/Tool","sourceRoot":")" + RootText + R"(/Source","graphRoot":")" + RootText + R"(/Build")";
        Write("Manifest.json", "{" + Identity + R"(,"toolVersion":1,"codemodel":")" + RootText +
                                   R"(/Model.json","registrations":")" + RootText + R"(/Registrations.json"})");
        WriteModel(R"({"name":"Release","targets":[
          {"id":"foundation","name":"Foundation","jsonFile":"Foundation.json"},
          {"id":"core","name":"Core","jsonFile":"Core.json"},
          {"id":"core2","name":"Core","jsonFile":"OtherCore.json"},
          {"id":"reader","name":"Reader","jsonFile":"Reader.json"},
          {"id":"unrelated","name":"Unrelated","jsonFile":"Unrelated.json"},
          {"id":"direct","name":"DirectTests","jsonFile":"Direct.json"},
          {"id":"discovery","name":"PanguTestDiscovery","jsonFile":"Discovery.json"},
          {"id":"prepare","name":"PrepareTests","jsonFile":"Prepare.json"}],
          "abstractTargets":[{"id":"external","name":"Vendor::Library","jsonFile":"External.json"}]})");
        WriteTarget("Foundation.json", "foundation", "Foundation", R"("dependencies":[{"id":"reader"}])");
        WriteTarget(
            "Core.json", "core", "Core",
            R"("dependencies":[{"id":"foundation"}],"sources":[{"path":"Core/Shared.cpp"},{"path":"Core/Shared.cpp"},{"path":"Core/Made.cpp","isGenerated":true},{"path":"../Outside.cpp"}])");
        WriteTarget("OtherCore.json", "core2", "Core", R"("sources":[{"path":"Core/Different.cpp"}])");
        WriteTarget("Reader.json", "reader", "Reader",
                    R"("dependencies":[{"id":"core"}],"linkLibraries":[{"id":"external"},{"fragment":"m"}])");
        WriteTarget("Unrelated.json", "unrelated", "Unrelated", R"("dependencies":[{"id":"direct"},{"id":"prepare"}])");
        WriteTarget("Direct.json", "direct", "DirectTests",
                    R"("dependencies":[{"id":"core"}],"sources":[{"path":"Core/Shared.cpp"}])", "EXECUTABLE");
        WriteTarget("Discovery.json", "discovery", "PanguTestDiscovery",
                    R"("dependencies":[{"id":"direct"},{"id":"unrelated"}])", "UTILITY");
        WriteTarget("Prepare.json", "prepare", "PrepareTests", R"("dependencies":[{"id":"core"}])", "UTILITY");
        WriteTarget("External.json", "external", "Vendor::Library",
                    R"("imported":true,"sources":[{"path":"Vendor/Library.h"}])", "INTERFACE_LIBRARY");
        WriteRegistrations(
            R"({"kind":"target","name":"DirectTests","area":"build","tier":"precommit","buildTargets":["DirectTests"],"inputs":[],"inputsComplete":true},
           {"kind":"name","name":"Check","area":"toolchain","tier":"fast","buildTargets":["PrepareTests"],"inputs":["Check.cmake"],"inputsComplete":true})");
    }

    void Write(std::string_view name, std::string_view contents) const
    {
        std::ofstream output{Root / name, std::ios::binary};
        output << contents;
        ASSERT_TRUE(output.good()) << name;
    }

    void WriteTarget(std::string_view file, std::string_view id, std::string_view name, std::string_view fields,
                     std::string_view type = "STATIC_LIBRARY") const
    {
        Write(file, R"({"id":")" + std::string{id} + R"(","name":")" + std::string{name} + R"(","type":")" +
                        std::string{type} + R"(","paths":{"source":".","build":"."},)" + std::string{fields} + "}");
    }

    void WriteModel(std::string_view configs) const
    {
        Write("Model.json", R"({"kind":"codemodel","version":{"major":2,"minor":0},"paths":{"source":")" + RootText +
                                R"(/Source","build":")" + RootText + R"(/Build"},"configurations":[)" +
                                std::string{configs} + "]}");
    }

    void WriteRegistrations(std::string_view rows) const
    {
        std::string data{rows};
        for (std::size_t pos = 0; (pos = data.find(R"("kind":)", pos)) != std::string::npos;)
        {
            const auto field = R"("sourceDirectory":")" + RootText + R"(/Source",)";
            data.insert(pos, field);
            pos += field.size() + 1;
        }
        Write("Registrations.json",
              "{" + Identity + R"(,"registrations":[)" + data +
                  R"(],"buildDependencies":[{"area":"toolchain","tier":"fast","buildTargets":["PrepareTests"]}]})");
    }

    [[nodiscard]] std::expected<Graph, std::string> Load() const { return ReadGraph(Root / "Manifest.json"); }

    [[nodiscard]] std::expected<Rules, std::string> LoadRules() const { return ReadRules(Root / "Rules.json"); }

private:
    fs::path Root;
    std::string RootText;
    std::string Identity;
};

TEST_F(GraphRead, KeepsSharedOwnersAndCutsTestingEdges)
{
    const auto graph = Load();
    ASSERT_TRUE(graph.has_value()) << graph.error();
    ASSERT_TRUE(graph->OwnersByPath.contains("Core/Shared.cpp"));
    EXPECT_EQ(graph->OwnersByPath.at("Core/Shared.cpp"), (std::set<std::string>{"core", "direct"}));
    EXPECT_FALSE(graph->OwnersByPath.contains("Core/Made.cpp"));
    EXPECT_FALSE(graph->OwnersByPath.contains("../Outside.cpp"));
    EXPECT_FALSE(graph->OwnersByPath.contains("Vendor/Library.h"));
    ASSERT_TRUE(graph->IdsByName.contains("Core"));
    EXPECT_EQ(graph->IdsByName.at("Core"), (std::set<std::string>{"core", "core2"}));
    ASSERT_TRUE(graph->ConsumersById.contains("foundation"));
    EXPECT_EQ(graph->ConsumersById.at("foundation"), (std::set<std::string>{"core"}));
    ASSERT_TRUE(graph->ConsumersById.contains("core"));
    EXPECT_EQ(graph->ConsumersById.at("core"), (std::set<std::string>{"direct", "reader"}));
    ASSERT_TRUE(graph->ConsumersById.contains("reader"));
    EXPECT_EQ(graph->ConsumersById.at("reader"), (std::set<std::string>{"foundation"}));
    ASSERT_TRUE(graph->ConsumersById.contains("external"));
    EXPECT_EQ(graph->ConsumersById.at("external"), (std::set<std::string>{"reader"}));
    EXPECT_FALSE(graph->ConsumersById.contains("direct"));
    EXPECT_FALSE(graph->ConsumersById.contains("prepare"));
    ASSERT_TRUE(graph->RegistrationsByInput.contains("Check.cmake"));
    ASSERT_EQ(graph->RegistrationsByInput.at("Check.cmake").size(), 1U);
    EXPECT_EQ(graph->Registrations.at(*graph->RegistrationsByInput.at("Check.cmake").begin()).Area, "toolchain");
    ASSERT_TRUE(graph->AreaTargets.contains("toolchain"));
    ASSERT_TRUE(graph->AreaTargets.at("toolchain").contains("fast"));
    EXPECT_EQ(graph->AreaTargets.at("toolchain").at("fast"), (std::set<std::string>{"PrepareTests"}));
}

TEST_F(GraphRead, RejectsMissingDependency)
{
    WriteTarget("Core.json", "core", "Core", R"("dependencies":[{"id":"absent"}])");
    EXPECT_FALSE(Load().has_value());
}

TEST_F(GraphRead, RejectsInvalidDependencyIdEvenWithLinkFragment)
{
    for (const std::string_view field : {"linkLibraries", "interfaceLinkLibraries"})
    {
        for (const std::string_view id : {"null", "42", "\"\"", R"("invalid\u0000id")"})
        {
            SCOPED_TRACE(field);
            SCOPED_TRACE(id);
            WriteTarget("Core.json", "core", "Core",
                        "\"" + std::string{field} + R"(":[{"fragment":"m","id":)" + std::string{id} + "}]");
            EXPECT_FALSE(Load().has_value());
        }
    }
}

TEST_F(GraphRead, RejectsAmbiguousConfiguration)
{
    WriteModel(R"({"name":"Release","targets":[]},{"name":"Release","targets":[]})");
    EXPECT_FALSE(Load().has_value());
}

TEST_F(GraphRead, RejectsConflictingRegistration)
{
    WriteRegistrations(
        R"({"kind":"target","name":"DirectTests","area":"build","tier":"precommit","buildTargets":["DirectTests"],"inputs":[],"inputsComplete":true},
       {"kind":"target","name":"DirectTests","area":"toolchain","tier":"precommit","buildTargets":["DirectTests"],"inputs":[],"inputsComplete":true})");
    EXPECT_FALSE(Load().has_value());
}

TEST_F(GraphRead, SelectionUsesCurrentGraphForOldAndNewPaths)
{
    const auto graph = Load();
    ASSERT_TRUE(graph.has_value()) << graph.error();
    Write("Rules.json",
          R"({
            "version":1,
            "modules":[{"root":"Core","targets":["Core"],"areas":[],"publicRoots":["Core/Public/"],
                        "privateRoots":["Core/Private/"],"exclusiveInputs":["Core/Public/Old.h"]}],
            "consumers":[{"path":"Core/","areas":[],"registrations":["Check"]}],
            "fallback":[{"path":"Shaders/","reason":"untracked shader consumers"}]
          })");
    const auto rules = LoadRules();
    ASSERT_TRUE(rules.has_value()) << rules.error();
    Request request{
        .Tier = "precommit",
        .Strategy = "merge-base",
        .Changes = {{.Status = 'D', .Path = "Core/Public/Old.h"}, {.Status = 'A', .Path = "Core/Shared.cpp"}},
    };
    const auto moved = Select(*graph, request, *rules);
    ASSERT_TRUE(moved.has_value()) << moved.error();
    EXPECT_EQ(moved->Mode, "selected");
    EXPECT_EQ(moved->Areas, (std::set<std::string>{"build", "toolchain"}));
    request.Changes.push_back({.Status = 'M', .Path = "Shaders/Scene.fsl"});
    const auto shader = Select(*graph, request, *rules);
    ASSERT_TRUE(shader.has_value()) << shader.error();
    EXPECT_EQ(shader->Mode, "fallback");
    request.Changes = {{.Status = 'D', .Path = "Core/Shared.cpp"}};
    const auto deleted = Select(*graph, request, *rules);
    ASSERT_TRUE(deleted.has_value()) << deleted.error();
    EXPECT_EQ(deleted->Mode, "fallback");
}

TEST_F(GraphRead, SelectionRejectsInvalidRules)
{
    Write("Rules.json",
          R"({"version":1,"modules":[],"consumers":[{"path":"../Outside","areas":["build"],"registrations":[]}],
              "fallback":[]})");
    EXPECT_FALSE(LoadRules().has_value());
    Write("Rules.json", R"({"version":2,"modules":[],"consumers":[],"fallback":[]})");
    EXPECT_FALSE(LoadRules().has_value());
}

class Selection : public testing::Test
{
protected:
    void SetUp() override
    {
        FixtureGraph.TargetsById = {
            {"core", {.Name = "Core"}},
            {"reader", {.Name = "Reader"}},
            {"reader-tests", {.Name = "ReaderTests"}},
            {"direct", {.Name = "DirectTests"}},
            {"direct2", {.Name = "DirectOtherTests"}},
            {"support", {.Name = "Support"}},
            {"unmapped", {.Name = "Unmapped"}},
            {"later", {.Name = "LaterTests"}},
        };
        FixtureGraph.IdsByName = {{"Core", {"core"}}, {"Reader", {"reader"}}};
        FixtureGraph.ConsumersById = {
            {"core", {"reader"}},
            {"reader", {"reader-tests"}},
            {"support", {"direct", "reader-tests"}},
        };
        FixtureGraph.OwnersByPath = {
            {"Core/Private/Shared.cpp", {"core", "direct"}},
            {"Core/Private/Multi.cpp", {"core", "direct", "direct2"}},
            {"Core/Private/New.cpp", {"core"}},
            {"Core/Private/Library.cpp", {"core", "support"}},
            {"Core/Private/Unmapped.cpp", {"core", "unmapped"}},
            {"Broken/Impl.cpp", {"core"}},
            {"Tests/Invalid.cpp", {"direct"}},
            {"Reader/Private/Moved.cpp", {"reader"}},
            {"Tests/Support/Fixture.h", {"support"}},
            {"Tests/Direct.cpp", {"direct"}},
            {"Tests/Later.cpp", {"later"}},
        };
        FixtureGraph.Registrations = {
            {.Name = "CoreTests", .Area = "core", .Tier = "fast"},
            {.Name = "ReaderTests", .Area = "reader", .Tier = "fast"},
            {.Name = "DirectTests", .Area = "direct", .Tier = "fast"},
            {.Name = "ScriptCheck", .Area = "toolchain", .Tier = "fast"},
            {.Name = "DirectOtherTests", .Area = "oracle", .Tier = "fast"},
            {.Name = "LaterTests", .Area = "later", .Tier = "precommit"},
        };
        FixtureGraph.RegistrationsById = {{"reader-tests", {1}}, {"direct", {2}}, {"direct2", {4}}, {"later", {5}}};
        FixtureGraph.RegistrationsByInput = {{"Tests/Script.in", {3}}, {"Core/Private/New.cpp", {3}}};
        for (const auto& registration : FixtureGraph.Registrations)
        {
            FixtureGraph.AreaTargets[registration.Area][registration.Tier].insert(registration.Name);
        }
        FixtureRules.Modules = {
            {
                .Root = "Core",
                .Targets = {"Core"},
                .Areas = {"core"},
                .PublicRoots = {"Core/Public/"},
                .PrivateRoots = {"Core/Private/"},
                .ExclusiveInputs = {"Core/Private/Old.cpp", "Core/Public/Old.h"},
            },
            {.Root = "Reader", .Targets = {"Reader"}, .Areas = {"reader"}, .PrivateRoots = {"Reader/Private/"}},
            {.Root = "Broken", .Targets = {"Core", "MissingCore"}, .Areas = {"core"}},
        };
        FixtureRules.Consumers = {
            {.Path = "Core/", .Registrations = {"ScriptCheck"}},
            {.Path = "Core/Private/New.cpp", .Areas = {"direct"}},
            {.Path = "Tests/Invalid.cpp", .Areas = {"direct"}, .Registrations = {"MissingTest", "ScriptCheck"}},
        };
    }

    [[nodiscard]] std::expected<Decision, std::string> Run(std::vector<Change> changes, std::string tier = "fast",
                                                           std::set<std::string> manual = {}) const
    {
        return Select(
            FixtureGraph,
            {.Tier = std::move(tier), .Strategy = "head", .Changes = std::move(changes), .Manual = std::move(manual)},
            FixtureRules);
    }

    [[nodiscard]] std::expected<Decision, std::string> SelectFixture(const Request& request) const
    {
        return Select(FixtureGraph, request, FixtureRules);
    }

private:
    Graph FixtureGraph;
    Rules FixtureRules;
};

TEST(ProductionSelection, AddsCrossGraphAndScannerHitsAfterPathClassification)
{
    const auto sourceRoot = fs::path{__FILE__}.parent_path().parent_path().parent_path().parent_path();
    const auto rules = ReadRules(sourceRoot / "cmake/Testing/AffectedRules.json");
    ASSERT_TRUE(rules.has_value()) << rules.error();

    constexpr std::string_view kLog = "Source/Runtime/Log/Private/LogFormat.cpp";
    constexpr std::string_view kMapping = "Source/Runtime/Input/Private/Content/MappingCodec.cpp";
    constexpr std::string_view kScene = "Source/Runtime/ECS/Private/Content/SceneDocumentCodec.cpp";
    Graph graph{
        .TargetsById =
            {
                {"log", {.Name = "PanguLog"}},
                {"input", {.Name = "PanguInput"}},
                {"ecs", {.Name = "PanguECS"}},
                {"foundation", {.Name = "PanguFoundation"}},
            },
        .IdsByName =
            {
                {"PanguLog", {"log"}},
                {"PanguInput", {"input"}},
                {"PanguECS", {"ecs"}},
                {"PanguFoundation", {"foundation"}},
            },
        .OwnersByPath =
            {
                {std::string{kLog}, {"log"}},
                {std::string{kMapping}, {"input"}},
                {std::string{kScene}, {"ecs"}},
            },
        .Registrations =
            {
                {.Name = "LogTests", .Area = "log", .Tier = "fast"},
                {.Name = "InputTests", .Area = "input", .Tier = "fast"},
                {.Name = "EcsTests", .Area = "ecs", .Tier = "fast"},
                {.Name = "SceneGraphTests", .Area = "scene-graph", .Tier = "fast"},
                {.Name = "FoundationTests", .Area = "foundation", .Tier = "fast"},
                {.Name = "PlatformMacroUsage", .Area = "toolchain", .Tier = "precommit"},
                {.Name = "BuildTools.PanguBuildTool.BuiltinCook", .Area = "build", .Tier = "precommit"},
            },
    };

    const auto select = [&](std::string_view path, std::string tier)
    {
        return Select(graph, {.Tier = std::move(tier), .Changes = {{.Status = 'M', .Path = std::string{path}}}},
                      *rules);
    };
    const auto fast = select(kLog, "fast");
    ASSERT_TRUE(fast.has_value()) << fast.error();
    EXPECT_EQ(fast->Areas, (std::set<std::string>{"log"}));
    EXPECT_EQ(fast->ExcludedAreas, (std::set<std::string>{"toolchain (precommit)"}));

    const auto log = select(kLog, "precommit");
    ASSERT_TRUE(log.has_value()) << log.error();
    EXPECT_EQ(log->Areas, (std::set<std::string>{"log", "toolchain"}));

    for (const auto path : {
             kMapping,
             kScene,
             std::string_view{"Source/Runtime/Input/Private/Content/MappingCodec.h"},
             std::string_view{"Source/Runtime/ECS/Private/Content/SceneDocumentCodec.h"},
             std::string_view{"Source/Runtime/Foundation/Public/PortableAssetPath.h"},
         })
    {
        SCOPED_TRACE(path);
        const auto decision = select(path, "precommit");
        ASSERT_TRUE(decision.has_value()) << decision.error();
        EXPECT_EQ(decision->Mode, "selected");
        EXPECT_TRUE(decision->Areas.contains("build"));
    }

    for (const auto* path : {
             "Unknown.h",
             "Source/Runtime/Input/Private/Content/Unknown.cpp",
             "Source/Runtime/ECS/Private/Content/Unknown.input",
         })
    {
        SCOPED_TRACE(path);
        const auto decision = select(path, "precommit");
        ASSERT_TRUE(decision.has_value()) << decision.error();
        EXPECT_EQ(decision->Mode, "fallback");
    }
}

TEST_F(Selection, PropagatesByTierAndMergesManual)
{
    const std::set<std::string> fast{"core", "direct", "toolchain"};
    const std::set<std::string> all{"core", "direct", "reader", "toolchain"};
    const std::vector<Change> privateChange{{.Status = 'M', .Path = "Core/Private/Shared.cpp"}};
    const auto local = Run(privateChange);
    ASSERT_TRUE(local.has_value()) << local.error();
    EXPECT_EQ(local->Areas, fast);
    EXPECT_TRUE(local->Limited);
    EXPECT_EQ(local->Targets, (std::set<std::string>{"CoreTests", "DirectTests", "ScriptCheck"}));
    EXPECT_EQ(Run(privateChange, "precommit")->Areas, all);
    EXPECT_EQ(Run(privateChange, "fast", {"reader"})->Areas, all);
    EXPECT_EQ(Run({{.Status = 'A', .Path = "Core/Public/New.h"}})->Areas,
              (std::set<std::string>{"core", "reader", "toolchain"}));
}

TEST_F(Selection, PreservesAllOwnersAndExplicitConsumers)
{
    EXPECT_EQ(Run({{.Status = 'M', .Path = "Core/Private/Multi.cpp"}})->Areas,
              (std::set<std::string>{"core", "direct", "oracle", "toolchain"}));
    EXPECT_EQ(Run({{.Status = 'M', .Path = "Tests/Support/Fixture.h"}})->Areas,
              (std::set<std::string>{"direct", "reader"}));
    EXPECT_EQ(Run({{.Status = 'M', .Path = "Tests/Direct.cpp"}})->Areas, (std::set<std::string>{"direct"}));
    EXPECT_EQ(Run({{.Status = 'M', .Path = "Tests/Script.in"}})->Areas, (std::set<std::string>{"toolchain"}));
    EXPECT_EQ(Run({{.Status = 'A', .Path = "Core/Private/New.cpp"}})->Areas,
              (std::set<std::string>{"core", "direct", "toolchain"}));
}

TEST_F(Selection, TraversesOtherDirectOwnersOfPrivateSources)
{
    const auto shared = Run({{.Status = 'M', .Path = "Core/Private/Library.cpp"}});
    ASSERT_TRUE(shared.has_value()) << shared.error();
    EXPECT_EQ(shared->Mode, "selected");
    EXPECT_EQ(shared->Areas, (std::set<std::string>{"core", "direct", "reader", "toolchain"}));
    EXPECT_TRUE(shared->Limited);

    const auto unmapped = Run({{.Status = 'M', .Path = "Core/Private/Unmapped.cpp"}});
    ASSERT_TRUE(unmapped.has_value()) << unmapped.error();
    EXPECT_EQ(unmapped->Mode, "fallback");
    EXPECT_EQ(Run({{.Status = 'M', .Path = "Core/Private/Unmapped.cpp"}}, "precommit")->Mode, "fallback");
}

TEST_F(Selection, DoesNotIgnorePartiallyUnresolvedRules)
{
    const auto consumers = Run({{.Status = 'M', .Path = "Tests/Invalid.cpp"}});
    ASSERT_TRUE(consumers.has_value()) << consumers.error();
    EXPECT_EQ(consumers->Mode, "fallback");
    EXPECT_TRUE(
        std::ranges::any_of(consumers->Reasons, [](const auto& reason) { return reason.contains("MissingTest"); }));

    const auto module = Run({{.Status = 'M', .Path = "Broken/Impl.cpp"}});
    ASSERT_TRUE(module.has_value()) << module.error();
    EXPECT_EQ(module->Mode, "fallback");
    EXPECT_TRUE(
        std::ranges::any_of(module->Reasons, [](const auto& reason) { return reason.contains("MissingCore"); }));
}

TEST_F(Selection, FallsBackForUnknownImpactAndValidatesManual)
{
    EXPECT_FALSE(Run({{.Status = 'M', .Path = "Tests/Later.cpp"}}).has_value());
    const auto mixed = Run({{.Status = 'M', .Path = "Tests/Later.cpp"}}, "fast", {"direct"});
    ASSERT_TRUE(mixed.has_value()) << mixed.error();
    EXPECT_EQ(mixed->Areas, (std::set<std::string>{"direct"}));
    EXPECT_FALSE(mixed->Excluded.empty());
    EXPECT_EQ(
        Run({{.Status = 'M', .Path = "Tests/Direct.cpp"}, {.Status = 'M', .Path = "Unknown.cpp"}}, "fast", {"core"})
            ->Mode,
        "fallback");
    EXPECT_FALSE(Run({{.Status = 'M', .Path = "Unknown.cpp"}}, "fast", {"missing"}).has_value());
    EXPECT_EQ(Run({{.Status = 'A', .Path = "Core/Private/Missing.cpp"}})->Mode, "fallback");
    EXPECT_EQ(Run({{.Status = 'D', .Path = "Core/Private/Shared.cpp"}})->Mode, "fallback");
}

TEST_F(Selection, MergesCurrentAndProvenOldPathImpacts)
{
    const std::set<std::string> privateAreas{"core", "direct", "toolchain"};
    const std::set<std::string> publicAreas{"core", "direct", "reader", "toolchain"};
    const std::vector<Change> renamed{
        {.Status = 'D', .Path = "Core/Private/Old.cpp"},
        {.Status = 'A', .Path = "Core/Private/New.cpp"},
    };
    const auto decision = Run(renamed);
    ASSERT_TRUE(decision.has_value()) << decision.error();
    EXPECT_EQ(decision->Areas, privateAreas);
    EXPECT_EQ(Run({renamed.back(), renamed.front(), renamed.back()})->Areas, decision->Areas);
    EXPECT_EQ(
        Run({{.Status = 'D', .Path = "Core/Public/Old.h"}, {.Status = 'A', .Path = "Core/Private/New.cpp"}})->Areas,
        publicAreas);
    EXPECT_EQ(
        Run({{.Status = 'D', .Path = "Core/Private/Old.cpp"}, {.Status = 'A', .Path = "Reader/Private/Moved.cpp"}})
            ->Areas,
        (std::set<std::string>{"core", "reader", "toolchain"}));
}

TEST_F(Selection, IgnoresOnlyEligibleDocumentation)
{
    Request request{
        .Tier = "fast",
        .Strategy = "head",
        .Changes = {{.Status = 'M', .Path = "docs/Note.md"}},
        .Documentation = {"docs/"},
    };
    const auto docs = SelectFixture(request);
    ASSERT_TRUE(docs.has_value()) << docs.error();
    EXPECT_EQ(docs->Mode, "skip");
    request.Changes.front().Status = 'D';
    request.Changes.push_back({.Status = 'M', .Path = "Tests/Direct.cpp"});
    const auto mixed = SelectFixture(request);
    ASSERT_TRUE(mixed.has_value()) << mixed.error();
    EXPECT_EQ(mixed->Areas, (std::set<std::string>{"direct"}));
    request.Changes.front().Status = 'T';
    const auto typeChange = SelectFixture(request);
    ASSERT_TRUE(typeChange.has_value()) << typeChange.error();
    EXPECT_EQ(typeChange->Mode, "fallback");
    request.Changes.front().Status = 'S';
    const auto submodule = SelectFixture(request);
    ASSERT_TRUE(submodule.has_value()) << submodule.error();
    EXPECT_EQ(submodule->Mode, "fallback");
}
} // namespace
} // namespace pg::build::affected
