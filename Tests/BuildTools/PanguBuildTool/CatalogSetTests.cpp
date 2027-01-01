#include "AssetRegistryFixture.h"
#include "BuiltinCook.h"
#include "BuiltinCookFixture.h"
#include "CatalogPolicy.h"
#include "CatalogWriter.h"
#include "StageFixture.h"

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <DerivedDataKey.h>
#include <InputIndex.h>
#include <InputMapping.h>
#include <MappingIdentity.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build::test
{
namespace
{
using namespace deployment;
using CatalogSet = StageFixture;

const Identity kSetIdentity{.ProjectId = "00000000000000000000000000000001", .Target = "windows"};
const ProductKey kSceneId{.Asset = "00000000000000000000000000000001"};
const ProductKey kMaterialId{.Asset = "00000000000000000000000000000002"};
const ProductKey kTextureId{.Asset = "00000000000000000000000000000003"};
const ProductKey kMeshId{.Asset = "00000000000000000000000000000004"};
const ProductKey kExternalId{.Asset = "00000000000000000000000000000005"};

[[nodiscard]] Catalog OneCatalog(std::string_view owner, const ProductKey& id, std::string_view kind,
                                 std::string_view key)
{
    const CatalogProduct product{
        .Id = id,
        .Kind = std::string{kind},
        .Encoding = "test",
        .EncodingVersion = 1,
        .Member = "product.bin",
        .Key = std::string{key},
    };
    return {
        .Identity = kSetIdentity,
        .Owner = std::string{owner},
        .Products = {product},
        .Members = {{.Name = "product.bin", .Sha256 = std::string(64, '0')}},
    };
}

[[nodiscard]] CatalogDependency Edge(const ProductKey& target, std::string_view kind, std::string_view load)
{
    return {
        .Id = target,
        .Kind = std::string{kind},
        .Load = std::string{load},
        .Location = "Local",
        .Scope = "Runtime",
    };
}

[[nodiscard]] InstallMap BaseInstall()
{
    return {
        .Owners =
            {
                {"Engine", {.Provider = "engine"}},
                {"Project", {.Provider = "game"}},
                {"EnginePlugin/forge", {.Provider = "forge"}},
                {"ProjectPlugin/map", {.Provider = "map", .Dependencies = {{"EnginePlugin/forge", true}}}},
            },
    };
}

TEST_F(CatalogSet, MergedGraph)
{
    const auto install = BaseInstall();
    const std::array base{
        OneCatalog("Project", kSceneId, "Scene", "/Game/World"),
        OneCatalog("ProjectPlugin/map", kMaterialId, "Material", "/Map/Material"),
        OneCatalog("Engine", kTextureId, "Texture", "/Engine/Texture"),
        OneCatalog("EnginePlugin/forge", kMeshId, "Mesh", "/Forge/Mesh"),
    };
    auto catalogs = base;
    catalogs.front().Products.front().Dependencies = {
        Edge(kMaterialId, "Material", "Hard"),
        Edge(kTextureId, "Texture", "Soft"),
    };
    catalogs.at(1).Products.front().Dependencies = {
        Edge(kTextureId, "Texture", "Hard"),
        Edge(kTextureId, "Texture", "Soft"),
        Edge(kMeshId, "Mesh", "Soft"),
    };
    const auto indexed = IndexCatalogs(catalogs, install);
    ASSERT_TRUE(indexed);
    const auto textureReferenceCount =
        std::ranges::count(indexed->Products.at(kMaterialId).Product.Dependencies, kTextureId, &CatalogDependency::Id);
    EXPECT_EQ(textureReferenceCount, 2U);
    const auto textureMainCount = indexed->Blocks.count({.Owner = kTextureId, .Kind = BlockKind::kMain});
    EXPECT_EQ(textureMainCount, 1U);
    EXPECT_EQ(indexed->VirtualKeys.at("/engine/texture"), kTextureId);

    auto duplicate = base;
    duplicate.at(2).Products.front().Id = kSceneId;
    ASSERT_TRUE(ValidateCatalog(duplicate.front(), kSetIdentity));
    ASSERT_TRUE(ValidateCatalog(duplicate.at(2), kSetIdentity));
    const auto duplicateProvider = IndexCatalogs(duplicate, install);
    EXPECT_FALSE(duplicateProvider);
    ASSERT_FALSE(duplicateProvider);
    EXPECT_TRUE(duplicateProvider.error().Member.contains("Project"));
    EXPECT_TRUE(duplicateProvider.error().Member.contains("Engine"));

    auto duplicateKey = base;
    duplicateKey.at(2).Products.front().Key = "/game/world";
    ASSERT_TRUE(ValidateCatalog(duplicateKey.at(2), kSetIdentity));
    EXPECT_FALSE(IndexCatalogs(duplicateKey, install));

    auto unclaimed = base;
    unclaimed.front().Members.insert(unclaimed.front().Members.begin(),
                                     {.Name = "orphan.bin", .Sha256 = std::string(64, '0')});
    EXPECT_FALSE(IndexCatalogs(unclaimed, install));

    auto mixedIdentity = base;
    mixedIdentity.back().Identity.Target = "linux";
    EXPECT_FALSE(IndexCatalogs(mixedIdentity, install));
    auto unauthorizedInstall = install;
    unauthorizedInstall.Owners.erase("EnginePlugin/forge");
    EXPECT_FALSE(IndexCatalogs(catalogs, unauthorizedInstall));
    auto transitiveOnly = install;
    transitiveOnly.Owners.at("ProjectPlugin/map").Dependencies.clear();
    EXPECT_FALSE(IndexCatalogs(catalogs, transitiveOnly));

    auto wrongKind = catalogs;
    wrongKind.front().Products.front().Dependencies.front().Kind = "Scene";
    EXPECT_FALSE(IndexCatalogs(wrongKind, install));
    auto missingLocal = catalogs;
    missingLocal.front().Products.front().Dependencies.back().Id = kExternalId;
    EXPECT_FALSE(IndexCatalogs(missingLocal, install));

    auto cycle = catalogs;
    cycle.at(1).Products.front().Dependencies.push_back(Edge(kSceneId, "Scene", "Hard"));
    const auto hardCycle = IndexCatalogs(cycle, install);
    EXPECT_FALSE(hardCycle);
    ASSERT_FALSE(hardCycle);
    EXPECT_TRUE(hardCycle.error().Member.contains("Project/product.bin"));
    EXPECT_TRUE(hardCycle.error().Member.contains("ProjectPlugin/map/product.bin"));
    cycle.at(1).Products.front().Dependencies.back().Load = "Soft";
    const auto mixedCycle = IndexCatalogs(cycle, install);
    EXPECT_TRUE(mixedCycle);
    cycle.front().Products.front().Dependencies = {Edge(kSceneId, "Scene", "Soft")};
    const auto softCycle = IndexCatalogs(cycle, install);
    EXPECT_TRUE(softCycle);

    auto reusable = install;
    reusable.Owners.at("ProjectPlugin/map").Reusable = true;
    reusable.Owners.at("ProjectPlugin/map").Dependencies.emplace("ProjectPlugin/helper", true);
    reusable.Owners.emplace("ProjectPlugin/helper", OwnerBinding{.Provider = "helper"});
    auto projectPath = base;
    projectPath.back().Owner = "ProjectPlugin/helper";
    projectPath.back().Products.front().Dependencies = {Edge(kSceneId, "Scene", "Soft")};
    projectPath.at(1).Products.front().Dependencies = {Edge(kMeshId, "Mesh", "Soft")};
    const auto nonReusableClosure = IndexCatalogs(projectPath, reusable);
    ASSERT_FALSE(nonReusableClosure);
    EXPECT_EQ(nonReusableClosure.error().Field, "dependencies.reusable");
    EXPECT_TRUE(nonReusableClosure.error().Member.contains("ProjectPlugin/helper/product.bin -> Project/product.bin"));
}

TEST_F(CatalogSet, External)
{
    auto install = BaseInstall();
    install.ExternalProducts.emplace(
        kExternalId,
        ExternalProduct{.Owner = "ProjectPlugin/download", .Provider = "download", .Kind = "Texture", .Dlc = true});
    auto catalog = OneCatalog("Project", kSceneId, "Scene", "/Game/World");
    auto external = Edge(kExternalId, "Texture", "Soft");
    external.Location = "External";
    external.Provider = "download";
    catalog.Products.front().Dependencies.push_back(external);
    auto catalogs = std::array{catalog};
    const auto declaredSoftExternal = IndexCatalogs(catalogs, install);
    EXPECT_TRUE(declaredSoftExternal);
    ASSERT_TRUE(declaredSoftExternal);
    EXPECT_FALSE(declaredSoftExternal->Products.contains(kExternalId));
    EXPECT_TRUE(CheckStartupProviders(*declaredSoftExternal));
    auto undeclared = install;
    undeclared.ExternalProducts.clear();
    const auto undeclaredExternal = IndexCatalogs(catalogs, undeclared);
    EXPECT_FALSE(undeclaredExternal);

    catalogs.front().Products.front().Dependencies.front().Load = "Hard";
    const auto optionalHardExternal = IndexCatalogs(catalogs, install);
    EXPECT_FALSE(optionalHardExternal);
    install.ExternalProducts.at(kExternalId).Required = true;
    const auto declaredHardExternal = IndexCatalogs(catalogs, install);
    ASSERT_TRUE(declaredHardExternal);
    EXPECT_FALSE(CheckStartupProviders(*declaredHardExternal));

    auto enginePlugin = OneCatalog("EnginePlugin/forge", kMeshId, "Mesh", "/Forge/Mesh");
    enginePlugin.Products.front().Dependencies = {Edge(kSceneId, "Scene", "Soft")};
    catalog.Products.front().Dependencies.clear();
    const auto enginePluginToProject = IndexCatalogs(std::array{enginePlugin, catalog}, install);
    EXPECT_FALSE(enginePluginToProject);

    install.ExternalProducts.at(kExternalId).Dlc = false;
    install.Owners.emplace("ProjectPlugin/download", OwnerBinding{.Provider = "download"});
    auto installed =
        std::array{catalogs.front(), OneCatalog("ProjectPlugin/download", kExternalId, "Texture", "/Download/Texture")};
    const auto declaredAndInstalled = IndexCatalogs(installed, install);
    ASSERT_TRUE(declaredAndInstalled);
    EXPECT_TRUE(CheckStartupProviders(*declaredAndInstalled));
    installed.back().Owner = "ProjectPlugin/map";
    EXPECT_FALSE(IndexCatalogs(installed, install));
}

TEST_F(CatalogSet, MountedSoftExternalDlc)
{
    constexpr ProductId kMaterial{.Asset = {.Low = 0x6000}};
    constexpr std::string_view kProvider = "engine.release";
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    workspace.Write("Material.material",
                    R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":)"
                    R"({"asset":"00000000000000000000000000000005","load":"Soft","location":"External"}})");
    const auto release = workspace.Work() / "Engine/Release";
    WriteAssetFixture(release / "Texture.png", "用于解析外部产品的纹理来源");
    WriteAssetFixture(
        release / "Texture.png.meta",
        R"({"version":1,"asset":"00000000000000000000000000000005","importer":"BaseColorTexture","settings":{}})");
    auto request = StageRequest(workspace);
    auto mounts = std::vector(request.Scan.Mounts.begin(), request.Scan.Mounts.end());
    mounts.push_back({
        .VirtualPrefix = "/Release",
        .PhysicalRoot = release,
        .Owner = "engine",
        .Delivery = AssetMountDelivery{.ProviderPluginId = std::string{kProvider}, .Dlc = true},
    });
    const std::array roots{kMaterial};
    request.Scan.Mounts = mounts;
    request.Scan.Analysis.InitialMappings = {};
    request.Selection.Roots = roots;
    unsigned accepts = 0;
    const auto cooked = CookForStage(
        request,
        [&](const StageView& view) -> ddc::Result<void>
        {
            ++accepts;
            const auto install = BuildInstallMap(view, kDomains);
            if (!install)
            {
                return std::unexpected(install.error());
            }
            const auto external = install->ExternalProducts.find(kExternalId);
            EXPECT_NE(external, install->ExternalProducts.end());
            if (external != install->ExternalProducts.end())
            {
                EXPECT_EQ(external->second.Owner, "Engine");
                EXPECT_EQ(external->second.Provider, kProvider);
                EXPECT_EQ(external->second.Kind, "Texture");
                EXPECT_TRUE(external->second.Dlc);
                EXPECT_FALSE(external->second.Required);
            }
            const auto catalogs = MakeCatalogs(view, kSetIdentity, {});
            if (!catalogs)
            {
                return std::unexpected(catalogs.error());
            }
            EXPECT_EQ(catalogs->size(), 1U);
            EXPECT_EQ(std::ranges::count(*catalogs, "Project", &Catalog::Owner), 1);
            const auto index = IndexCatalogs(*catalogs, *install);
            if (!index)
            {
                return std::unexpected(ddc::Error{.Key = index.error().Field, .Reason = index.error().Member});
            }
            EXPECT_EQ(index->Products.size(), 1U);
            EXPECT_FALSE(index->Products.contains(kExternalId));
            if (!index->Products.empty())
            {
                const auto& dependencies = index->Products.begin()->second.Product.Dependencies;
                EXPECT_EQ(dependencies.size(), 1U);
                if (!dependencies.empty())
                {
                    EXPECT_EQ(dependencies.front().Id, kExternalId);
                    EXPECT_EQ(dependencies.front().Location, "External");
                    EXPECT_EQ(dependencies.front().Load, "Soft");
                    EXPECT_EQ(dependencies.front().Provider, kProvider);
                }
            }
            auto withDlc = *catalogs;
            withDlc.push_back(OneCatalog("Engine", kExternalId, "Texture", "/Release/Texture"));
            EXPECT_FALSE(IndexCatalogs(withDlc, *install));
            const auto startup = CheckStageInputs(view, *index);
            if (!startup)
            {
                return std::unexpected(startup.error());
            }
            return {};
        });
    EXPECT_EQ(accepts, 1U);
    ASSERT_TRUE(cooked) << Explain(cooked.error());
}

TEST_F(CatalogSet, OwnerMountDelivery)
{
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    auto request = StageRequest(workspace);
    request.Scan.Analysis.InitialMappings = {};
    auto mounts = std::vector(request.Scan.Mounts.begin(), request.Scan.Mounts.end());
    ASSERT_EQ(mounts.front().Owner, "game");
    request.Scan.Mounts = mounts;
    mounts.front().Delivery = AssetMountDelivery{.ProviderPluginId = "game"};
    const auto base = CookForStage(request,
                                   [](const StageView& view) -> ddc::Result<void>
                                   {
                                       const auto install = BuildInstallMap(view, kDomains);
                                       if (!install)
                                       {
                                           return std::unexpected(install.error());
                                       }
                                       return {};
                                   });
    ASSERT_TRUE(base) << Explain(base.error());
    for (const auto& delivery : {
             AssetMountDelivery{.ProviderPluginId = "supplement"},
             AssetMountDelivery{.ProviderPluginId = "game", .Dlc = true},
         })
    {
        mounts.front().Delivery = delivery;
        bool checked = false;
        const auto cooked = CookForStage(request,
                                         [&](const StageView& view) -> ddc::Result<void>
                                         {
                                             checked = true;
                                             const auto install = BuildInstallMap(view, kDomains);
                                             EXPECT_FALSE(install);
                                             if (!install)
                                             {
                                                 return std::unexpected(install.error());
                                             }
                                             return {};
                                         });
        EXPECT_TRUE(checked);
        ASSERT_FALSE(cooked);
        EXPECT_EQ(cooked.error().Key, "/Game/scenes/origin.scene");
    }
}

TEST_F(CatalogSet, CrossRootInputs)
{
    constexpr ProductId kEngineActive{.Asset = {.Low = 0x3001}};
    constexpr ProductId kEngineInactive{.Asset = {.Low = 0x3002}};
    const CookWorkspace workspace(TestRoot());
    ASSERT_NO_FATAL_FAILURE(workspace.Prepare());
    for (const auto id : {kEngineActive, kEngineInactive})
    {
        auto input = Json::parse(asset_tools::test::kInputDocument, nullptr, false);
        const auto hex = FormatAssetId(id.Asset);
        input.at("asset") = hex;
        WriteAssetFixture(workspace.Work() / "Engine/Assets/Input" / (hex + ".input"), input.dump());
    }
    const auto active = input::content::ParseMappingId(FormatAssetId(kEngineActive.Asset));
    const auto inactive = input::content::ParseMappingId(FormatAssetId(kEngineInactive.Asset));
    if (!active || !inactive)
    {
        FAIL() << "测试映射身份无效";
    }
    const std::array initial{
        input::MappingActivation{.Id = *active, .Priority = 4},
        input::MappingActivation{.Id = kMappings.front().Id, .Priority = -2},
    };
    const std::array roots{kEngineInactive};
    auto request = StageRequest(workspace);
    request.Scan.Analysis.InitialMappings = initial;
    request.Selection.Roots = roots;
    const auto verify = [&](const StageView& view) -> ddc::Result<void>
    {
        const auto install = BuildInstallMap(view, kDomains);
        EXPECT_TRUE(install);
        if (!install)
        {
            return std::unexpected(install.error());
        }
        const auto catalogs = MakeCatalogs(view, kSetIdentity, {});
        EXPECT_TRUE(catalogs);
        if (!catalogs)
        {
            return std::unexpected(catalogs.error());
        }
        const auto index = IndexCatalogs(*catalogs, *install);
        EXPECT_TRUE(index);
        if (!index)
        {
            return std::unexpected(ddc::Error{.Reason = index.error().Member});
        }
        const auto startup = CheckStageInputs(view, *index);
        EXPECT_TRUE(startup);
        if (!startup)
        {
            return std::unexpected(startup.error());
        }
        EXPECT_EQ(startup->Mappings.size(), 3U);
        const auto& inputIndex = index->Blocks.at({.Owner = Package{}, .Kind = BlockKind::kInputIndex});
        EXPECT_EQ(index->Owners.at(inputIndex.CatalogOrdinal), "Project");
        EXPECT_EQ(inputIndex.Member.Name, kInputIndexName);
        const auto expectedOrder = std::vector{initial.front().Id, initial.back().Id};
        std::vector<input::MappingId> initialIds;
        std::vector<std::int32_t> priorities;
        for (const auto& activation : startup->InitialMappings)
        {
            initialIds.push_back(activation.Id);
            priorities.push_back(activation.Priority);
        }
        EXPECT_EQ(initialIds, expectedOrder);
        EXPECT_EQ(priorities, (std::vector<std::int32_t>{4, -2}));

        const auto owner = CookOwner{.Domain = AssetDomain::kEngine, .Id = "engine"};
        const auto path = view.Candidate.OwnerDirectory(owner) / input::content::RecipeMember(*inactive);
        const auto original = ReadCookFile(path);
        auto damaged = original;
        if (!damaged.empty())
        {
            damaged.front() = '!';
        }
        WriteAssetFixture(path, damaged);
        const auto damagedInactive = CheckStageInputs(view, *index);
        EXPECT_FALSE(damagedInactive);
        WriteAssetFixture(path, original);
        return {};
    };
    const auto cooked = CookForStage(request, verify);
    ASSERT_TRUE(cooked) << Explain(cooked.error());

    request.Scan.Analysis.InitialMappings = {};
    request.Selection.Roots = {};
    const auto emptyCook = CookForStage(request,
                                        [&](const StageView& view) -> ddc::Result<void>
                                        {
                                            const auto install = BuildInstallMap(view, kDomains);
                                            if (!install)
                                            {
                                                return std::unexpected(install.error());
                                            }
                                            auto catalogs = MakeCatalogs(view, kSetIdentity, {});
                                            if (!catalogs)
                                            {
                                                return std::unexpected(catalogs.error());
                                            }
                                            const auto index = IndexCatalogs(*catalogs, *install);
                                            if (!index)
                                            {
                                                return std::unexpected(ddc::Error{.Reason = index.error().Member});
                                            }
                                            const auto result = CheckStageInputs(view, *index);
                                            if (!result)
                                            {
                                                return std::unexpected(result.error());
                                            }
                                            const auto& empty = *result;
                                            EXPECT_TRUE(empty.Mappings.empty());
                                            EXPECT_TRUE(empty.InitialMappings.empty());
                                            EXPECT_TRUE(index->Blocks.empty());
                                            catalogs->front().Members.push_back(
                                                {.Name = std::string{kInputIndexName}, .Sha256 = std::string(64, '0')});
                                            EXPECT_FALSE(IndexCatalogs(*catalogs, *install));
                                            return {};
                                        });
    ASSERT_TRUE(emptyCook) << Explain(emptyCook.error());
}
} // namespace
} // namespace pg::build::test
