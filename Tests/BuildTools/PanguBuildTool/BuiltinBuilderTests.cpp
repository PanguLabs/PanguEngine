#include "AssetFixture.h"
#include "AssetRegistryFixture.h"
#include "AssetWorkspace.h"
#include "BuiltinBuilder.h"
#include "TestWorkspace.h"

#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

namespace pg::build::test
{
namespace
{
using namespace asset_tools;
using namespace asset_tools::test;
namespace fs = std::filesystem;

constexpr ProductId kFirstTexture{.Asset = {.Low = 0x5000}};
constexpr ProductId kSecondTexture{.Asset = {.Low = 0x5001}};
constexpr ProductId kFirstScene{.Asset = {.Low = 0x1000}};
constexpr ProductId kSecondScene{.Asset = {.Low = 0x1001}};
constexpr std::string_view kSceneDoc = R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000",
    "nodes":[],"placements":[],"overrides":[]})";
constexpr std::string_view kFirstMeta =
    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})";
constexpr std::string_view kPresetMeta =
    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture",
        "preset":"00000000000000000000000000007001","settings":{"maxSize":8192}})";
constexpr std::string_view kPng{
    "\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x00\x01\x00\x00\x00\x01"
    "\x08\x04\x00\x00\x00\xb5\x1c\x0c\x02\x00\x00\x00\x0bIDAT\x78\xda\x63\x64\xf8"
    "\x0f\x00\x01\x05\x01\x01\x27\x18\xe3\x66\x00\x00\x00\x00IEND\xae\x42\x60\x82",
    68,
};

class BuiltinBuilder : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = pg::test::CreateTestWorkspace(cwd, "Run-" + std::to_string(run));
        ASSERT_TRUE(directory);
        Root = *directory;
    }

    [[nodiscard]] const fs::path& WorkspaceRoot() const { return Root; }

    [[nodiscard]] std::expected<CookPlan, CookError> Plan(std::span<const ProductId> roots, std::string_view project,
                                                          AnalysisContext analysis = {})
    {
        const std::array owners{
            AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kEngine, .Id = "engine"}},
            AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = project}},
        };
        const AssetDomainInputs domains{.Owners = owners};
        const std::array mounts{
            AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = WorkspaceRoot() / "Engine", .Owner = "engine"},
        };
        AssetRegistry registry;
        analysis.Target = "Android";
        analysis.MaxTextureSize = 8192;
        analysis.Domains = &domains;
        const auto scan = registry.Refresh({.Mounts = mounts, .Analysis = analysis});
        return PlanCook(scan, {.Mounts = mounts, .Domains = domains, .Roots = roots});
    }

    [[nodiscard]] ddc::Result<ddc::Cache> CacheFor(ddc::DomainType type, std::string_view checkout)
    {
        const auto workspace = WorkspaceRoot() / checkout;
        std::error_code error;
        fs::create_directories(workspace, error);
        EXPECT_FALSE(error);
        const auto domain =
            ddc::ResolveDomain({.Type = type, .BuildRoot = WorkspaceRoot() / "Build", .Checkout = workspace});
        if (!domain)
        {
            return std::unexpected(domain.error());
        }
        return ddc::OpenCache(*domain, {});
    }

private:
    fs::path Root;
};

[[nodiscard]] ddc::Result<ddc::Lease> Generate(ddc::Cache& cache, const ddc::Request& request, int& calls)
{
    return cache.GetOrBuild(request,
                            [&] -> ddc::Result<std::vector<ddc::Value>>
                            {
                                ++calls;
                                std::vector<ddc::Value> values;
                                values.reserve(request.ExpectedValues.size());
                                for (const auto& spec : request.ExpectedValues)
                                {
                                    values.push_back({.Spec = spec, .Data = {std::byte{0x46}}, .Metadata = {}});
                                }
                                return values;
                            });
}

TEST_F(BuiltinBuilder, BindCurrentIdentity)
{
    const auto engine = WorkspaceRoot() / "Engine";
    WriteAssetFixture(engine / "first.png", kPng);
    WriteAssetFixture(engine / "second.png", kPng);
    WriteAssetFixture(engine / "first.png.meta", kFirstMeta);
    WriteAssetFixture(engine / "second.png.meta", kOriginTileMeta);
    WriteAssetFixture(engine / "first.scene", kSceneDoc);
    WriteAssetFixture(engine / "second.scene", ReplaceFixtureValue(kSceneDoc, "1000", "1001"));
    const std::array roots{kFirstTexture, kSecondTexture, kFirstScene, kSecondScene};
    const auto plan = Plan(roots, "project-a");
    ASSERT_TRUE(plan) << plan.error().Issue.Reason;
    const auto tasks = PlanTasks(*plan, {.Target = "Android"});
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    ASSERT_EQ(tasks->size(), roots.size());

    const auto sceneA = DescribeTask(tasks->at(0));
    const auto sceneB = DescribeTask(tasks->at(1));
    ASSERT_TRUE(sceneA);
    ASSERT_TRUE(sceneB);
    const auto sceneAKey = sceneA->Key;
    const auto sceneBKey = sceneB->Key;
    EXPECT_NE(sceneAKey, sceneBKey);

    const auto firstTask = tasks->at(2);
    const auto secondTask = tasks->at(3);
    const auto firstRequest = DescribeTask(firstTask);
    const auto secondRequest = DescribeTask(secondTask);
    ASSERT_TRUE(firstRequest) << firstRequest.error().Reason;
    ASSERT_TRUE(secondRequest) << secondRequest.error().Reason;
    EXPECT_EQ(firstRequest->Key, secondRequest->Key);
    auto cache = CacheFor(ddc::DomainType::kEngine, "Engine");
    ASSERT_TRUE(cache) << cache.error().Reason;
    int textureCalls{};
    const auto firstLease = Generate(*cache, *firstRequest, textureCalls);
    ASSERT_TRUE(firstLease) << firstLease.error().Reason;
    const auto secondLease = Generate(*cache, *secondRequest, textureCalls);
    ASSERT_TRUE(secondLease);
    const auto firstProducts = BindProducts(firstTask, *firstLease);
    const auto secondProducts = BindProducts(secondTask, *secondLease);
    ASSERT_TRUE(firstProducts);
    ASSERT_TRUE(secondProducts);
    const auto& first = firstProducts->front();
    const auto& second = secondProducts->front();
    EXPECT_EQ(textureCalls, 1);
    EXPECT_NE(first.Id, second.Id);
    EXPECT_EQ(first.Hash, second.Hash);
    EXPECT_NE(first.Member, second.Member);
    EXPECT_EQ(first.Member, "Textures/first.tex");
    EXPECT_EQ(second.Member, "Textures/second.tex");
    EXPECT_EQ(first.Bytes, second.Bytes);
    EXPECT_NE(first.Bytes.data(), second.Bytes.data());

    auto wrong = firstTask;
    wrong.Outputs.front().Kind = AssetKind::kMesh;
    const auto wrongKind = BindProducts(wrong, *firstLease);
    EXPECT_FALSE(wrongKind.has_value());
    wrong = firstTask;
    wrong.Outputs.front().Member = "../texture.tex";
    EXPECT_FALSE(DescribeTask(wrong));
    wrong = firstTask;
    wrong.Outputs.front().Member = "Textures//alias.tex";
    EXPECT_FALSE(DescribeTask(wrong));
    wrong = firstTask;
    wrong.Outputs.front().References.push_back({.Edge = {.To = kSecondTexture}, .Kind = AssetKind::kTexture});
    EXPECT_FALSE(DescribeTask(wrong));
    auto duplicate = *plan;
    duplicate.Products.push_back(duplicate.Products.front());
    EXPECT_FALSE(PlanTasks(duplicate, {.Target = "Android"}));
    EXPECT_FALSE(firstRequest->Validate({}));
    int sceneCalls{};
    const auto sceneLease = Generate(*cache, *sceneA, sceneCalls);
    ASSERT_TRUE(sceneLease);
    EXPECT_FALSE(BindProducts(tasks->at(1), *sceneLease));
    const auto missingValue = cache->GetOrBuild(*sceneB, [] -> ddc::Result<std::vector<ddc::Value>> { return {}; });
    EXPECT_FALSE(missingValue);
}

TEST_F(BuiltinBuilder, EffectiveInputs)
{
    const auto engine = WorkspaceRoot() / "Engine";
    WriteAssetFixture(engine / "first.png", kPng);
    WriteAssetFixture(engine / "first.png.meta", kPresetMeta);
    WriteAssetFixture(engine / "quality.importpreset", kPreset);
    const std::array roots{kFirstTexture};
    const BuildSettings settings{.Target = "Android", .TextureFingerprint = "forge-v1"};
    auto cook = Plan(roots, "project-a");
    ASSERT_TRUE(cook) << cook.error().Issue.Reason;
    auto tasks = PlanTasks(*cook, settings);
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    const auto androidMaxSize = tasks->front().TextureMaxSize;
    EXPECT_EQ(androidMaxSize, 8192U);
    const auto before = DescribeTask(tasks->front());
    ASSERT_TRUE(before);
    const auto keyBefore = before->Key;

    WriteAssetFixture(engine / "quality.importpreset", ReplaceFixtureValue(kPreset, "2048", "1024"));
    EXPECT_FALSE(PlanTasks(*cook, settings));
    cook = Plan(roots, "project-a");
    ASSERT_TRUE(cook);
    tasks = PlanTasks(*cook, settings);
    ASSERT_TRUE(tasks);
    const auto after = DescribeTask(tasks->front());
    ASSERT_TRUE(after);
    const auto keyAfterShadowedPresetChange = after->Key;
    EXPECT_EQ(keyBefore, keyAfterShadowedPresetChange);

    auto sharedCache = CacheFor(ddc::DomainType::kEngine, "Engine");
    ASSERT_TRUE(sharedCache) << sharedCache.error().Reason;
    int sharedEngineCalls{};
    ASSERT_TRUE(tasks->front().SharedEngine);
    ASSERT_TRUE(Generate(*sharedCache, *after, sharedEngineCalls));

    const auto projectB = Plan(roots, "project-b");
    ASSERT_TRUE(projectB);
    const auto tasksB = PlanTasks(*projectB, settings);
    ASSERT_TRUE(tasksB);
    ASSERT_TRUE(tasksB->front().SharedEngine);
    const auto requestB = DescribeTask(tasksB->front());
    ASSERT_TRUE(requestB);
    ASSERT_TRUE(Generate(*sharedCache, *requestB, sharedEngineCalls));
    const auto sharedEngineCallsAfterProjectB = sharedEngineCalls;
    EXPECT_EQ(sharedEngineCallsAfterProjectB, 1);

    WriteAssetFixture(engine / "first.png.meta", kFirstMeta);
    const std::array overrides{
        ProjectImportSettings{
            .Importer = "BaseColorTexture",
            .Settings = {.MaxSize = TextureSizeSetting{.Value = 8192}},
        },
    };
    const auto privateCook = Plan(roots, "project-a", {.ProjectSettings = overrides});
    ASSERT_TRUE(privateCook) << privateCook.error().Issue.Reason;
    const auto privateTasks = PlanTasks(*privateCook, settings);
    ASSERT_TRUE(privateTasks);
    EXPECT_FALSE(privateTasks->front().SharedEngine);
    auto privateCache = CacheFor(ddc::DomainType::kNativeProject, "CheckoutA");
    ASSERT_TRUE(privateCache) << privateCache.error().Reason;
    const auto privateRequest = DescribeTask(privateTasks->front());
    ASSERT_TRUE(privateRequest);
    int privateVariantCalls{};
    ASSERT_TRUE(Generate(*privateCache, *privateRequest, privateVariantCalls));
    EXPECT_EQ(privateVariantCalls, 1);

    auto updated = settings;
    updated.TextureFingerprint = "forge-v2";
    const auto newTasks = PlanTasks(*privateCook, updated);
    ASSERT_TRUE(newTasks);
    const auto newRequest = DescribeTask(newTasks->front());
    ASSERT_TRUE(newRequest);
    const auto oldToolKey = privateRequest->Key;
    const auto newToolKey = newRequest->Key;
    EXPECT_NE(oldToolKey, newToolKey);
    const auto oldStats = privateCache->Statistics();
    ASSERT_TRUE(oldStats);
    ASSERT_TRUE(Generate(*privateCache, *newRequest, privateVariantCalls));
    const auto newStats = privateCache->Statistics();
    ASSERT_TRUE(newStats);
    const auto newToolCasBytesWritten = newStats->NewObjectBytes - oldStats->NewObjectBytes;
    EXPECT_EQ(newToolCasBytesWritten, 0U);
}

TEST_F(BuiltinBuilder, MultiValueMesh)
{
    constexpr ProductId kPartA{.Asset = {.Low = 0x4000}, .SubId = 1};
    constexpr ProductId kPartB{.Asset = {.Low = 0x4000}, .SubId = 3};
    constexpr std::array kRoots{kPartA, kPartB};
    constexpr std::array kImporters{kFixtureMesh};
    constexpr std::array kSourceKeys{
        ImportedSourceProduct{.Key = "part-a", .Kind = AssetKind::kMesh},
        ImportedSourceProduct{.Key = "part-b", .Kind = AssetKind::kMesh},
    };
    const std::array sources{ImportedSourceProducts{.File = "/Engine/parts.gltf", .Products = kSourceKeys}};
    const auto engine = WorkspaceRoot() / "Engine";
    WriteAssetFixture(engine / "Parts.gltf", kGltf);
    WriteAssetFixture(engine / "Parts.gltf.meta",
                      R"({"version":1,"asset":"00000000000000000000000000004000",
                        "importer":"FixtureMesh","settings":{},"nextSubId":4,"products":[
                        {"subId":1,"kind":"Mesh","sourceKey":"part-a"},{"subId":3,"kind":"Mesh","sourceKey":"part-b"}]})");
    const auto plan = Plan(kRoots, "project-a", {.AdditionalImporters = kImporters, .ImportedProducts = sources});
    ASSERT_TRUE(plan) << plan.error().Issue.Reason;
    const auto tasks = PlanTasks(*plan, {.Target = "Android"});
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    ASSERT_EQ(tasks->size(), 1U);
    const auto& task = tasks->front();
    const auto request = DescribeTask(task);
    ASSERT_TRUE(request) << request.error().Reason;
    ASSERT_EQ(request->ExpectedValues.size(), 2U);
    EXPECT_EQ(request->ExpectedValues.at(0).Name, "part/part-a");
    EXPECT_EQ(request->ExpectedValues.at(1).Name, "part/part-b");

    auto cache = CacheFor(ddc::DomainType::kEngine, "Engine");
    ASSERT_TRUE(cache);
    int calls{};
    const auto lease = Generate(*cache, *request, calls);
    ASSERT_TRUE(lease);
    const auto products = BindProducts(task, *lease);
    ASSERT_TRUE(products);
    ASSERT_EQ(products->size(), 2U);
    EXPECT_EQ(products->at(0).Id, kPartA);
    EXPECT_EQ(products->at(1).Id, kPartB);
    auto alias = task;
    alias.Outputs.at(0).Member = "Meshes/Case.bin";
    alias.Outputs.at(1).Member = "meshes/case.bin";
    EXPECT_FALSE(DescribeTask(alias));
    auto wrongEncoding = task;
    wrongEncoding.Outputs.front().Version = 2;
    EXPECT_FALSE(BindProducts(wrongEncoding, *lease));
    EXPECT_FALSE(request->Validate(lease->Values().first(1)));
}

TEST_F(BuiltinBuilder, SceneEffectiveComposition)
{
    const auto engine = WorkspaceRoot() / "Engine";
    WriteOriginFixture(engine);
    const std::array roots{kFirstScene};
    const auto cook = Plan(roots, "project-a");
    ASSERT_TRUE(cook) << cook.error().Issue.Reason;
    const auto tasks = PlanTasks(*cook, {.Target = "Android"});
    ASSERT_TRUE(tasks) << tasks.error().Key << tasks.error().Location << tasks.error().Reason;
    const auto firstTask = std::ranges::find(*tasks, BuildTaskKind::kScene, &BuildTask::Kind);
    ASSERT_NE(firstTask, tasks->end());
    const auto request = DescribeTask(*firstTask);
    ASSERT_TRUE(request) << request.error().Reason;
    const auto scene = ComposeBuildScene(*firstTask);
    ASSERT_TRUE(scene) << scene.error().Reason;
    ASSERT_EQ(scene->Resources.size(), 2U);
    EXPECT_EQ(scene->Resources.at(0).Key, "0");
    EXPECT_EQ(scene->Resources.at(1).Key, "1");
    EXPECT_TRUE(
        std::ranges::any_of(scene->Resources, [](const BuildSceneResource& resource)
                            { return resource.Reference.Edge.To == GraphNode{ProductId{.Asset = {.Low = 0x6001}}}; }));

    // 改动被放置覆盖的 Prefab 材质，并修改场景作者搜索标签。
    WriteAssetFixture(engine / "Prefabs/panel.prefab", ReplaceFixtureValue(kOriginPanel, "6000", "6001"));
    WriteAssetFixture(engine / "Scenes/origin.scene",
                      ReplaceFixtureValue(kOriginScene, R"("nodes":)", R"("tags":["Search.New"],"nodes":)"));
    const auto changed = Plan(roots, "project-a");
    ASSERT_TRUE(changed) << changed.error().Issue.Reason;
    const auto changedTasks = PlanTasks(*changed, {.Target = "Android"});
    ASSERT_TRUE(changedTasks) << changedTasks.error().Reason;
    const auto nextTask = std::ranges::find(*changedTasks, BuildTaskKind::kScene, &BuildTask::Kind);
    ASSERT_NE(nextTask, changedTasks->end());
    const auto nextRequest = DescribeTask(*nextTask);
    ASSERT_TRUE(nextRequest);
    EXPECT_EQ(request->Key, nextRequest->Key);
}

TEST_F(BuiltinBuilder, PrivateSceneSchema)
{
    const auto engine = WorkspaceRoot() / "Engine";
    const auto project = WorkspaceRoot() / "Game";
    WriteAssetFixture(project / "custom.schema.json",
                      R"({"version":1,"components":[{"id":"000000000000000000000000000000a1","fields":[
                        {"id":"000000000000000000000000000000b1","type":"000000000000000000000000000000c1",
                         "kind":"value","targetComponent":null,"mustBePresent":true}]}]})");
    WriteAssetFixture(engine / "custom.scene",
                      R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[
                        {"id":"00000000000000000000000000000001","name":"Custom","parent":null,"components":[
                        {"id":"000000000000000000000000000000a1","fields":[
                        {"id":"000000000000000000000000000000b1","value":{
                          "type":"000000000000000000000000000000c1","json":"42","reference":null}}]}]}],
                        "placements":[],"overrides":[]})");
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = engine, .Owner = "engine"},
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = project, .Owner = "game"},
    };
    constexpr std::array kOwners{
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kEngine, .Id = "engine"}},
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}},
    };
    const AssetDomainInputs domains{.Owners = kOwners};
    const auto files = ScanAssets(mounts);
    ASSERT_TRUE(files.Complete);
    const auto schemaInput = std::ranges::find(files.Files, "/Game/custom.schema.json", &FileRecord::Key);
    ASSERT_NE(schemaInput, files.Files.end());
    const scene::FieldSchema schema{
        {
            scene::ComponentId{.Low = 0xa1},
            {{scene::FieldId{.Low = 0xb1}, {.Type = {.Low = 0xc1}, .MustBePresent = true}}},
        },
    };
    AssetRegistry registry;
    const auto scan = registry.Refresh({
        .Mounts = mounts,
        .Analysis =
            {.SceneSchema = &schema, .SceneSchemaInput = &*schemaInput, .Target = "Windows", .Domains = &domains},
    });
    constexpr std::array kRoots{kFirstScene};
    const auto cook = PlanCook(scan, {.Mounts = mounts, .Domains = domains, .Roots = kRoots});
    ASSERT_TRUE(cook) << cook.error().Issue.Reason;
    const auto tasks = PlanTasks(*cook, {.Target = "Windows"});
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    ASSERT_EQ(tasks->size(), 1U);
    EXPECT_EQ(tasks->front().Owner.Domain, AssetDomain::kEngine);
    EXPECT_TRUE(tasks->front().Outputs.front().References.empty());
    EXPECT_FALSE(tasks->front().SharedEngine);
}

TEST_F(BuiltinBuilder, RejectsMismatchedAnalysisTarget)
{
    const auto engine = WorkspaceRoot() / "Engine";
    WriteAssetFixture(engine / "first.png", kPng);
    WriteAssetFixture(engine / "first.png.meta",
                      ReplaceFixtureValue(kPresetMeta, R"("settings":{"maxSize":8192})", R"("settings":{})"));
    WriteAssetFixture(engine / "target.importpreset", kPreset);
    constexpr std::array kRoots{kFirstTexture};
    const auto cook = Plan(kRoots, "project-a");
    ASSERT_TRUE(cook) << cook.error().Issue.Reason;
    const auto android = PlanTasks(*cook, {.Target = "Android"});
    ASSERT_TRUE(android);
    EXPECT_EQ(android->front().TextureMaxSize, 2048U);
    EXPECT_FALSE(PlanTasks(*cook, {.Target = "Windows"}));
}

TEST_F(BuiltinBuilder, RejectsForgedExternalProvider)
{
    constexpr ProductId kMaterial{.Asset = {.Low = 0x6000}};
    constexpr AssetOwner kProvider{.Domain = AssetDomain::kProjectPlugin, .Id = "provider"};
    constexpr std::array kOwners{
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}},
        AssetOwnerPolicy{.Owner = kProvider, .Enabled = false},
    };
    constexpr std::array kDeclarations{
        ExternalProductDeclaration{
            .Id = kFirstTexture,
            .Owner = kProvider,
            .ProviderPluginId = "provider",
            .Kind = AssetKind::kTexture,
            .DeclarationKey = "/Release/textures.catalog",
            .Digest = 13,
        },
    };
    const AssetDomainInputs domains{.Owners = kOwners, .TrustedExternalProducts = kDeclarations};
    const auto game = WorkspaceRoot() / "Game";
    WriteAssetFixture(game / "first.material",
                      R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":{
                        "asset":"00000000000000000000000000005000","load":"Soft","location":"External"}})");
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = game, .Owner = "game"}};
    AssetRegistry registry;
    const auto scan = registry.Refresh({.Mounts = mounts, .Analysis = {.Target = "Windows", .Domains = &domains}});
    constexpr std::array kRoots{kMaterial};
    const auto cook = PlanCook(scan, {.Mounts = mounts, .Domains = domains, .Roots = kRoots});
    ASSERT_TRUE(cook) << cook.error().Issue.Reason;
    const auto tasks = PlanTasks(*cook, {.Target = "Windows"});
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    const auto& task = tasks->front();
    const auto request = DescribeTask(task);
    ASSERT_TRUE(request) << request.error().Reason;
    auto cache = CacheFor(ddc::DomainType::kNativeProject, "Game");
    ASSERT_TRUE(cache);
    int calls{};
    const auto lease = Generate(*cache, *request, calls);
    ASSERT_TRUE(lease);
    ASSERT_TRUE(BindProducts(task, *lease));
    ASSERT_EQ(task.Outputs.front().References.size(), 1U);
    ASSERT_TRUE(task.Outputs.front().References.front().Provider);
    const auto reject = [&](auto change)
    {
        auto forged = task;
        change(*forged.Outputs.front().References.front().Provider);
        EXPECT_FALSE(BindProducts(forged, *lease));
    };
    reject([](CookProvider& provider) { provider.Id = "forged"; });
    reject([](CookProvider& provider) { provider.DeclarationKey = "/Release/forged.catalog"; });
    reject([](CookProvider& provider) { provider.Owner.Id = "forged-owner"; });
    reject([](CookProvider& provider) { ++provider.Digest; });
    auto forgedPlan = *cook;
    auto& forgedProvider = forgedPlan.Products.front().References.front().Provider;
    if (!forgedProvider)
    {
        ADD_FAILURE() << "缺少用于篡改用例的原始提供者";
        return;
    }
    ++forgedProvider->Digest;
    EXPECT_FALSE(PlanTasks(forgedPlan, {.Target = "Windows"}));

    auto currentDeclarations = kDeclarations;
    currentDeclarations.front().Digest = 29;
    auto currentDomains = domains;
    currentDomains.TrustedExternalProducts = currentDeclarations;
    const auto currentScan =
        registry.Refresh({.Mounts = mounts, .Analysis = {.Target = "Windows", .Domains = &currentDomains}});
    // 即使选择参数还带着上一轮声明，产品绑定也取自当前已判权的快照。
    const auto currentCook = PlanCook(currentScan, {.Mounts = mounts, .Domains = domains, .Roots = kRoots});
    ASSERT_TRUE(currentCook) << currentCook.error().Issue.Reason;
    const auto currentTasks = PlanTasks(*currentCook, {.Target = "Windows"});
    ASSERT_TRUE(currentTasks) << currentTasks.error().Reason;
    const auto& current = currentTasks->front();
    const auto currentRequest = DescribeTask(current);
    ASSERT_TRUE(currentRequest);
    EXPECT_EQ(currentRequest->Key, request->Key);
    const auto currentLease = Generate(*cache, *currentRequest, calls);
    ASSERT_TRUE(currentLease);
    EXPECT_EQ(calls, 1);
    const auto currentProducts = BindProducts(current, *currentLease);
    ASSERT_TRUE(currentProducts);
    const auto& currentProvider = currentProducts->front().References.front().Provider;
    if (!currentProvider)
    {
        ADD_FAILURE() << "本轮产品缺少提供者";
        return;
    }
    EXPECT_EQ(currentProvider->Digest, 29U);
    auto stale = current;
    stale.Outputs.front().References = task.Outputs.front().References;
    EXPECT_FALSE(BindProducts(stale, *currentLease));
}

TEST_F(BuiltinBuilder, UsesMountedOwnerForEmptyProvider)
{
    constexpr ProductId kMaterial{.Asset = {.Low = 0x6000}};
    constexpr std::array kOwners{
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kEngine, .Id = "engine"}},
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}},
    };
    constexpr std::array<std::string_view, 1> kRequired{"engine"};
    const AssetDomainInputs domains{.Owners = kOwners, .RequiredExternal = kRequired};
    const auto engine = WorkspaceRoot() / "Engine";
    const auto game = WorkspaceRoot() / "Game";
    WriteAssetFixture(engine / "first.png", kPng);
    WriteAssetFixture(engine / "first.png.meta", kFirstMeta);
    WriteAssetFixture(game / "first.material",
                      R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":{
                        "asset":"00000000000000000000000000005000","load":"Hard","location":"External"}})");
    const std::array mounts{
        AssetMount{
            .VirtualPrefix = "/Engine",
            .PhysicalRoot = engine,
            .Owner = "engine",
            .Delivery = AssetMountDelivery{},
        },
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = game, .Owner = "game"},
    };
    AssetRegistry registry;
    const auto scan = registry.Refresh({.Mounts = mounts, .Analysis = {.Target = "Windows", .Domains = &domains}});
    constexpr std::array kRoots{kMaterial};
    const auto cook = PlanCook(scan, {.Mounts = mounts, .Domains = domains, .Roots = kRoots});
    ASSERT_TRUE(cook) << cook.error().Issue.Reason;
    ASSERT_EQ(cook->Products.size(), 1U);
    const auto tasks = PlanTasks(*cook, {.Target = "Windows"});
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    const auto& task = tasks->front();
    const auto request = DescribeTask(task);
    ASSERT_TRUE(request) << request.error().Reason;
    auto cache = CacheFor(ddc::DomainType::kNativeProject, "Game");
    ASSERT_TRUE(cache);
    int calls{};
    const auto lease = Generate(*cache, *request, calls);
    ASSERT_TRUE(lease);
    const auto bound = BindProducts(task, *lease);
    ASSERT_TRUE(bound) << bound.error().Reason;
    const auto& references = bound->front().References;
    ASSERT_EQ(references.size(), 1U);
    EXPECT_EQ(references.front().Edge.Resolution, GraphResolution::kMounted);
    const auto& provider = references.front().Provider;
    if (!provider)
    {
        ADD_FAILURE() << "挂载的外部引用缺少提供者";
        return;
    }
    EXPECT_EQ(provider->Id, "engine");
    EXPECT_TRUE(provider->Required);
    EXPECT_TRUE(provider->DeclarationKey.empty());
}
} // namespace
} // namespace pg::build::test
