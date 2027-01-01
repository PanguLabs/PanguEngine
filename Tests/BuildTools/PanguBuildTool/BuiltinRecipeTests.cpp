#include "AssetCookPlan.h"
#include "AssetWorkspace.h"
#include "BuiltinBuilder.h"
#include "BuiltinRecipes.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>

#include "AssetRegistryFixture.h"
#include "DerivedDataKey.h"
#include "InputIndex.h"
#include "InputRecipe.h"
#include "MappingJson.h"
#include "SceneRecipeCodec.h"
#include "TestWorkspace.h"
#include <InputMapping.h>
#include <SceneContentTypes.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using namespace asset_tools::test;
using Json = nlohmann::json;
namespace content = input::content;

constexpr std::string_view kTransform = "[0.4,0,0,0,0,0.45,0,0,0,0,1,0,-0.45,0.25,0.5,1]";

std::string_view Text(std::span<const std::byte> bytes)
{
    // char 可以观察字节的对象表示。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

class BuiltinRecipes : public testing::Test
{
protected:
    void SetUp() override
    {
        std::error_code error;
        const auto cwd = fs::current_path(error);
        ASSERT_FALSE(error);
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto workspace = pg::test::CreateTestWorkspace(cwd, "Run-" + std::to_string(tick));
        ASSERT_TRUE(workspace);
        Root = *workspace;
    }

    [[nodiscard]] Result<std::vector<BuildTask>> Tasks(std::span<const ProductId> roots, AnalysisContext analysis = {})
    {
        constexpr std::array kOwners{AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}}};
        const AssetDomainInputs domains{.Owners = kOwners};
        const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = Root, .Owner = "game"}};
        analysis.Domains = &domains;
        analysis.Target = "Windows";
        AssetRegistry registry;
        const auto scan = registry.Refresh({.Mounts = mounts, .Analysis = analysis});
        const auto plan = PlanCook(scan, {.Mounts = mounts, .Domains = domains, .Roots = roots});
        if (!plan)
        {
            return std::unexpected(plan.error().Issue);
        }
        return PlanTasks(*plan, {.Target = "Windows"});
    }

    [[nodiscard]] const fs::path& WorkspaceRoot() const { return Root; }

private:
    fs::path Root;
};

TEST_F(BuiltinRecipes, RealSceneValues)
{
    WriteOriginFixture(WorkspaceRoot());
    auto scene = ReplaceFixtureValue(kOriginScene, "6001", "6000");
    scene = ReplaceFixtureValue(scene, R"(6000\"})", R"(6000\",\"load\":\"Soft\"})");
    scene = ReplaceFixtureValue(scene, R"("nodes":[])",
                                R"("nodes":[{
        "id":"00000000000000000000000000001001","name":"Root","parent":null,
        "components":[{"id":"70672e7363656e650000000000000001","fields":[
        {"id":"00000000000000000000000000000001","value":{
        "type":"70672e7363656e650000000000000001","json":")" +
                                    std::string(kTransform) + R"(","reference":null}}]}]}])");
    WriteAssetFixture(WorkspaceRoot() / "Scenes/origin.scene", scene);
    WriteAssetFixture(WorkspaceRoot() / "Prefabs/panel.prefab",
                      ReplaceFixtureValue(kOriginPanel, R"(4000\"})", R"(4000\",\"subId\":3,\"load\":\"Hard\"})"));
    WriteAssetFixture(WorkspaceRoot() / "Meshes/wall.gltf.meta",
                      R"({"version":1,"asset":"00000000000000000000000000004000",
                          "importer":"FixtureMesh","settings":{},"nextSubId":4,"products":[
                          {"subId":3,"kind":"Mesh","sourceKey":"part-b"}]})");
    constexpr std::array kImporters{
        ImporterDescription{
            .Name = "FixtureMesh",
            .SourceSuffix = ".gltf",
            .Kind = AssetKind::kMesh,
            .UsesProductMap = true,
        },
    };
    constexpr std::array kSourceKeys{ImportedSourceProduct{.Key = "part-b", .Kind = AssetKind::kMesh}};
    const std::array sources{ImportedSourceProducts{.File = "/Game/meshes/wall.gltf", .Products = kSourceKeys}};
    constexpr std::array kRoots{ProductId{.Asset = {.Low = 0x1000}}};
    const auto tasks = Tasks(kRoots, {.AdditionalImporters = kImporters, .ImportedProducts = sources});
    ASSERT_TRUE(tasks) << tasks.error().Key << tasks.error().Location << tasks.error().Reason;
    const auto sceneTask = std::ranges::find(*tasks, BuildTaskKind::kScene, &BuildTask::Kind);
    ASSERT_NE(sceneTask, tasks->end());
    const auto bytes = EncodeSceneAsset(*sceneTask);
    ASSERT_TRUE(bytes) << bytes.error().Reason;
    const auto wire = Json::from_cbor(Text(*bytes), true, false);
    ASSERT_TRUE(wire.is_array());
    ASSERT_EQ(wire.size(), 4U);
    EXPECT_EQ(wire.at(0), "PGSCENE");
    EXPECT_EQ(wire.at(1), 1);
    ASSERT_TRUE(wire.at(2).is_string());
    const auto decoded = scene::detail::DecodeSceneRecipe(wire.at(2).get_ref<const std::string&>());
    ASSERT_TRUE(decoded);
    const auto& nodes = decoded->Instances.at(0).Nodes;
    const auto& transform = nodes.at(0).Components.at(0).Fields.at(0);
    const auto* decodedTransform = std::get_if<std::string>(&transform.Data);
    ASSERT_NE(decodedTransform, nullptr);
    EXPECT_EQ(*decodedTransform, kTransform);
    const auto& sites = wire.at(3);
    ASSERT_EQ(sites.size(), 2U);
    const auto& planned = sceneTask->Outputs.at(0).References;
    ASSERT_EQ(planned.size(), sites.size());
    const auto& meshField = nodes.at(1).Components.at(0).Fields.at(0);
    const auto& materialField = nodes.at(1).Components.at(0).Fields.at(1);
    const auto* meshToken = std::get_if<scene::ResourceKey>(&meshField.Data);
    const auto* materialToken = std::get_if<scene::ResourceKey>(&materialField.Data);
    ASSERT_NE(meshToken, nullptr);
    ASSERT_NE(materialToken, nullptr);
    EXPECT_EQ(meshToken->Value, "0");
    EXPECT_EQ(materialToken->Value, "1");
    EXPECT_EQ(sites.at(0).at(1), 3U);
    EXPECT_EQ(sites.at(0).at(3), std::to_underlying(ReferenceLoad::kHard));
    EXPECT_EQ(sites.at(1).at(3), std::to_underlying(ReferenceLoad::kSoft));
    for (const auto& [field, row] : std::views::zip(nodes.at(1).Components.at(0).Fields, sites))
    {
        const auto ref = std::ranges::find_if(planned, [&](const PlannedReference& reference)
                                              { return reference.Edge.Location.Field.Field == field.Id; });
        ASSERT_NE(ref, planned.end());
        const auto& id = std::get<ProductId>(ref->Edge.To);
        EXPECT_EQ(row, Json::array({FormatAssetId(id.Asset), id.SubId, ref->Kind, ref->Edge.Policy.Load,
                                    ref->Edge.Policy.Location, ref->Edge.Policy.Scope}));
    }
    EXPECT_TRUE(ValidateRecipe(*sceneTask, *bytes));
    auto swapped = wire;
    std::swap(swapped.at(3).at(0), swapped.at(3).at(1));
    const auto swappedBytes = Json::to_cbor(swapped);
    EXPECT_FALSE(ValidateRecipe(*sceneTask, std::as_bytes(std::span(swappedBytes))));

    const auto material = std::ranges::find(*tasks, BuildTaskKind::kMaterial, &BuildTask::Kind);
    ASSERT_NE(material, tasks->end());
    EXPECT_EQ(material->Outputs.at(0).Member, "Materials/00000000000000000000000000006000.material.recipe");
    auto encodedMaterial = EncodeMaterial(*material);
    ASSERT_TRUE(encodedMaterial) << encodedMaterial.error().Reason;
    const auto materialWire = Json::from_cbor(Text(*encodedMaterial), true, false);
    EXPECT_EQ(materialWire,
              Json::array({"PGMATERIAL", 1, "00000000000000000000000000006000",
                           Json::array({"00000000000000000000000000005000", 0, AssetKind::kTexture,
                                        ReferenceLoad::kHard, ReferenceLocation::kLocal, ReferenceScope::kRuntime})}));
    EXPECT_TRUE(ValidateRecipe(*material, *encodedMaterial));
    auto changedMaterial = materialWire;
    changedMaterial.at(1) = 2;
    const auto wrongVersion = Json::to_cbor(changedMaterial);
    EXPECT_FALSE(ValidateRecipe(*material, std::as_bytes(std::span(wrongVersion))));
    changedMaterial = materialWire;
    changedMaterial.at(2) = "00000000000000000000000000006001";
    const auto wrongIdentity = Json::to_cbor(changedMaterial);
    EXPECT_FALSE(ValidateRecipe(*material, std::as_bytes(std::span(wrongIdentity))));
    changedMaterial = materialWire;
    changedMaterial.at(3).at(2) = AssetKind::kUnknown;
    const auto wrongKind = Json::to_cbor(changedMaterial);
    EXPECT_FALSE(ValidateRecipe(*material, std::as_bytes(std::span(wrongKind))));
    encodedMaterial->push_back(std::byte{});
    EXPECT_FALSE(ValidateRecipe(*material, *encodedMaterial));
    WriteAssetFixture(WorkspaceRoot() / "Materials/brick.material",
                      R"({"version":1,"asset":"00000000000000000000000000006000",
                          "baseColorTexture":{"asset":"00000000000000000000000000005000","scope":"EditorOnly"}})");
    constexpr std::array kMaterialOnly{ProductId{.Asset = {.Low = 0x6000}}};
    const auto editorOnly = Tasks(kMaterialOnly, {.AdditionalImporters = kImporters, .ImportedProducts = sources});
    ASSERT_TRUE(editorOnly) << editorOnly.error().Reason;
    ASSERT_EQ(editorOnly->size(), 1U);
    const auto& editorOnlyTask = editorOnly->front();
    const auto runtimeMaterial = EncodeMaterial(editorOnlyTask);
    ASSERT_TRUE(runtimeMaterial) << runtimeMaterial.error().Reason;
    const auto runtimeWire = Json::from_cbor(Text(*runtimeMaterial), true, false);
    ASSERT_TRUE(runtimeWire.is_array());
    EXPECT_TRUE(runtimeWire.at(3).is_null());
    EXPECT_TRUE(ValidateRecipe(editorOnlyTask, *runtimeMaterial));
}

TEST_F(BuiltinRecipes, BoundedCborEnvelope)
{
    WriteOriginFixture(WorkspaceRoot());
    constexpr std::array kRoots{ProductId{.Asset = {.Low = 0x1000}}, ProductId{.Asset = {.Low = 0x6000}}};
    const auto tasks = Tasks(kRoots);
    ASSERT_TRUE(tasks) << tasks.error().Reason;
    const auto scene = std::ranges::find(*tasks, BuildTaskKind::kScene, &BuildTask::Kind);
    const auto material = std::ranges::find(*tasks, BuildTaskKind::kMaterial, &BuildTask::Kind);
    ASSERT_NE(scene, tasks->end());
    ASSERT_NE(material, tasks->end());
    const auto authoredScene = EncodeSceneAsset(*scene);
    const auto authoredMaterial = EncodeMaterial(*material);
    ASSERT_TRUE(authoredScene);
    ASSERT_TRUE(authoredMaterial);

    // 外层数组头后一项为短文本魔数，对同一魔数分别使用分块和扩展长度表达。
    const auto checkEnvelope = [](const BuildTask& task, const Bytes& bytes)
    {
        constexpr auto kMagicLengthOffset = 1;
        constexpr auto kMagicDataOffset = 2;
        constexpr auto kShortText = 0x60U;
        const auto count = std::to_integer<unsigned>(bytes.at(kMagicLengthOffset)) - kShortText;
        ASSERT_LT(count, 24U);
        EXPECT_TRUE(ValidateRecipe(task, bytes));

        auto chunked = bytes;
        chunked.insert(chunked.begin() + kMagicLengthOffset, std::byte{0x7f});
        chunked.insert(chunked.begin() + kMagicDataOffset + count + 1, std::byte{0xff});
        EXPECT_FALSE(ValidateRecipe(task, chunked));

        auto longForm = bytes;
        longForm.at(kMagicLengthOffset) = std::byte{0x78};
        longForm.insert(longForm.begin() + kMagicDataOffset, static_cast<std::byte>(count));
        EXPECT_FALSE(ValidateRecipe(task, longForm));

        auto truncated = bytes;
        truncated.pop_back();
        EXPECT_FALSE(ValidateRecipe(task, truncated));

        auto outOfRange = bytes;
        outOfRange.at(kMagicLengthOffset) = std::byte{0x7b};
        outOfRange.insert(outOfRange.begin() + kMagicDataOffset, sizeof(std::uint64_t), std::byte{0xff});
        EXPECT_FALSE(ValidateRecipe(task, outOfRange));
    };
    checkEnvelope(*scene, *authoredScene);
    checkEnvelope(*material, *authoredMaterial);
}

TEST_F(BuiltinRecipes, MappingIndex)
{
    constexpr input::MappingId kId{.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}};
    const auto inactiveSource = ReplaceFixtureValue(kInputDocument, "3000", "3001");
    const auto first = WorkspaceRoot() / "Input/Gameplay.input";
    WriteAssetFixture(first, kInputDocument);
    WriteAssetFixture(WorkspaceRoot() / "Input/Inactive.input", inactiveSource);
    constexpr std::array kRoots{ProductId{.Asset = {.Low = 0x3000}}, ProductId{.Asset = {.Low = 0x3001}}};
    const auto makeMappings = [&] -> Result<std::vector<BoundProduct>>
    {
        const auto tasks = Tasks(kRoots);
        if (!tasks)
        {
            return std::unexpected(tasks.error());
        }
        std::vector<BoundProduct> mappings;
        for (const auto& task : *tasks)
        {
            auto bytes = EncodeMapping(task);
            if (!bytes)
            {
                return std::unexpected(bytes.error());
            }
            if (const auto checked = ValidateRecipe(task, *bytes); !checked)
            {
                return std::unexpected(checked.error());
            }
            const auto& output = task.Outputs.front();
            mappings.push_back({
                .Owner = task.Owner,
                .Id = output.Id,
                .Kind = output.Kind,
                .Member = output.Member,
                .Purpose = output.Purpose,
                .Length = bytes->size(),
                .Hash = ddc::HashBytes(*bytes),
                .Bytes = std::move(*bytes),
            });
        }
        return mappings;
    };
    const auto mappings = makeMappings();
    ASSERT_TRUE(mappings) << mappings.error().Reason;
    ASSERT_EQ(mappings->size(), 2U);
    const auto decoded = content::DecodeRecipe(kId, mappings->at(0).Bytes);
    ASSERT_TRUE(decoded);
    const auto authored = content::ReadSourceMapping(kId, Json::parse(kInputDocument));
    ASSERT_TRUE(authored);
    ASSERT_EQ(decoded->Bindings.size(), authored->Bindings.size());
    for (const auto& [actual, expected] : std::views::zip(decoded->Bindings, authored->Bindings))
    {
        EXPECT_EQ(content::WriteBinding(actual), content::WriteBinding(expected));
    }

    std::array initial{input::MappingActivation{.Id = kId, .Priority = 0}};
    const auto indexTask = MakeIndexTask(*mappings, initial);
    ASSERT_TRUE(indexTask) << indexTask.error().Reason;
    EXPECT_FALSE(indexTask->Outputs.at(0).Id.Asset.IsValid());
    EXPECT_EQ(indexTask->Outputs.at(0).Member, "Input/Index.json");
    const auto bytes = EncodeMappingIndex(*indexTask);
    ASSERT_TRUE(bytes) << bytes.error().Reason;
    EXPECT_TRUE(ValidateRecipe(*indexTask, *bytes));
    const auto index = content::DecodeInputIndex(Text(*bytes));
    ASSERT_TRUE(index);
    ASSERT_EQ(index->Entries.size(), 2U);
    EXPECT_EQ(index->Entries.at(0).Path, content::RecipeMember(kId));
    EXPECT_EQ(index->Entries.at(0).Digest, content::RecipeDigest(mappings->at(0).Bytes));
    ASSERT_EQ(index->InitialMappings.size(), 1U);
    EXPECT_EQ(index->InitialMappings.at(0).Priority, 0);
    const auto request = DescribeTask(*indexTask);
    ASSERT_TRUE(request);

    initial.at(0).Priority = 1;
    const auto indexOnly = MakeIndexTask(*mappings, initial);
    ASSERT_TRUE(indexOnly);
    const auto changedPriority = DescribeTask(*indexOnly);
    ASSERT_TRUE(changedPriority);
    EXPECT_NE(changedPriority->Key, request->Key);
    EXPECT_FALSE(ValidateRecipe(*indexOnly, *bytes));

    const auto before = Tasks(kRoots);
    ASSERT_TRUE(before);
    WriteAssetFixture(first, ReplaceFixtureValue(kInputDocument, "Keyboard.W", "Keyboard.A"));
    const auto after = Tasks(kRoots);
    ASSERT_TRUE(after);
    ASSERT_EQ(before->size(), after->size());
    for (const auto& [oldTask, newTask] : std::views::zip(*before, *after))
    {
        const auto oldRequest = DescribeTask(oldTask);
        const auto newRequest = DescribeTask(newTask);
        ASSERT_TRUE(oldRequest);
        ASSERT_TRUE(newRequest);
        EXPECT_EQ(oldRequest->Key != newRequest->Key, oldTask.Outputs.front().Id == kRoots.front());
    }
    const auto changed = makeMappings();
    ASSERT_TRUE(changed);
    const auto indexChanged = MakeIndexTask(*changed, initial);
    ASSERT_TRUE(indexChanged);
    const auto changedBinding = DescribeTask(*indexChanged);
    ASSERT_TRUE(changedBinding);
    EXPECT_NE(changedBinding->Key, changedPriority->Key);

    auto corrupt = *mappings;
    auto& inactive = corrupt.at(1);
    EXPECT_EQ(inactive.Id, kRoots.back());
    inactive.Bytes.at(0) = std::byte{};
    inactive.Hash = ddc::HashBytes(inactive.Bytes);
    EXPECT_FALSE(MakeIndexTask(corrupt, initial));
}
} // namespace
} // namespace pg::build
