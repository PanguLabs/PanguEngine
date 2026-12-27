#include "AssetDomains.h"
#include "AssetWorkspace.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace pg::asset_tools::test
{
namespace
{
using AssetDomains = AssetWorkspace;
using detail::DomainContext;
using detail::MountedReferenceTarget;
using detail::ValidateReference;

constexpr AssetOwner kEngine{.Domain = AssetDomain::kEngine, .Id = "engine"};
constexpr AssetOwner kEnginePlugin{.Domain = AssetDomain::kEnginePlugin, .Id = "engine-plugin"};
constexpr AssetOwner kGame{.Domain = AssetDomain::kProject, .Id = "game"};
constexpr AssetOwner kConsumer{.Domain = AssetDomain::kProjectPlugin, .Id = "consumer"};
constexpr AssetOwner kProvider{.Domain = AssetDomain::kProjectPlugin, .Id = "provider"};
constexpr ProductId kTarget{.Asset = {.Low = 0x6000}};
constexpr std::string_view kMaterial =
    R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":"00000000000000000000000000005000"})";
constexpr std::string_view kTextureMeta =
    R"({"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}})";
constexpr std::string_view kNode = R"({"id":"@node","name":"Wall","parent":null,"components":[
    {"id":"70672e7363656e650000000000000002","fields":[
    {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000004000\"}","reference":null}},
    {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002",
    "json":"{\"asset\":\"00000000000000000000000000006000\",\"load\":\"@load\"}","reference":null}}]}]})";

[[nodiscard]] std::string SceneNode(std::string_view id, std::string_view load)
{
    std::string result(kNode);
    result.replace(result.find("@node"), std::string_view("@node").size(), id);
    result.replace(result.find("@load"), std::string_view("@load").size(), load);
    return result;
}

[[nodiscard]] std::string Scene(std::string_view nodes)
{
    return R"({"version":2,"kind":"scene","asset":"00000000000000000000000000001000","nodes":[)" + std::string(nodes) +
           R"(],"placements":[],"overrides":[]})";
}

[[nodiscard]] ReferenceSite ProductSite()
{
    return {
        .Target = kTarget,
        .ExpectedKind = AssetKind::kMaterial,
        .Key = "/Source/world.scene",
        .Location = "/asset",
    };
}

void WriteMesh(const fs::path& path)
{
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(path / "Wall.gltf", R"({"asset":{"version":"2.0"}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        path / "Wall.gltf.meta",
        R"({"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}})"));
}

TEST_F(AssetDomains, DirectAccess)
{
    struct AccessCase
    {
        AssetOwner From;
        AssetOwner To;
        bool Direct{};
        bool Allowed{};
        bool FromDlc{};
        bool ToDlc{};
        ReferenceLocation Location{};
    };
    constexpr AssetOwner kOtherEnginePlugin{.Domain = AssetDomain::kEnginePlugin, .Id = "other-engine-plugin"};
    const std::array cases{
        AccessCase{.From = kEngine, .To = kEngine, .Direct = false, .Allowed = true},
        AccessCase{.From = kEngine, .To = kEnginePlugin, .Direct = true, .Allowed = false},
        AccessCase{.From = kEngine, .To = kGame, .Direct = true, .Allowed = false},
        AccessCase{.From = kEngine, .To = kProvider, .Direct = true, .Allowed = false},
        AccessCase{
            .From = kEngine,
            .To = kProvider,
            .Direct = true,
            .Allowed = false,
            .FromDlc = false,
            .ToDlc = true,
            .Location = ReferenceLocation::kExternal,
        },
        AccessCase{.From = kEnginePlugin, .To = kEngine, .Direct = false, .Allowed = true},
        AccessCase{.From = kEnginePlugin, .To = kEnginePlugin, .Direct = false, .Allowed = true},
        AccessCase{.From = kEnginePlugin, .To = kOtherEnginePlugin, .Direct = true, .Allowed = true},
        AccessCase{.From = kEnginePlugin, .To = kOtherEnginePlugin, .Direct = false, .Allowed = false},
        AccessCase{.From = kEnginePlugin, .To = kGame, .Direct = true, .Allowed = false},
        AccessCase{.From = kEnginePlugin, .To = kProvider, .Direct = true, .Allowed = false},
        AccessCase{
            .From = kEnginePlugin,
            .To = kOtherEnginePlugin,
            .Direct = true,
            .Allowed = false,
            .FromDlc = false,
            .ToDlc = true,
            .Location = ReferenceLocation::kExternal,
        },
        AccessCase{.From = kGame, .To = kEngine, .Direct = false, .Allowed = true},
        AccessCase{.From = kGame, .To = kEnginePlugin, .Direct = false, .Allowed = true},
        AccessCase{.From = kGame, .To = kGame, .Direct = false, .Allowed = true},
        AccessCase{.From = kGame, .To = kProvider, .Direct = false, .Allowed = true},
        AccessCase{.From = kGame, .To = kProvider, .Direct = false, .Allowed = false, .FromDlc = false, .ToDlc = true},
        AccessCase{
            .From = kGame,
            .To = kProvider,
            .Direct = false,
            .Allowed = true,
            .FromDlc = false,
            .ToDlc = true,
            .Location = ReferenceLocation::kExternal,
        },
        AccessCase{.From = kConsumer, .To = kEngine, .Direct = false, .Allowed = true},
        AccessCase{.From = kConsumer, .To = kEnginePlugin, .Direct = true, .Allowed = true},
        AccessCase{.From = kConsumer, .To = kEnginePlugin, .Direct = false, .Allowed = false},
        AccessCase{.From = kConsumer, .To = kGame, .Direct = false, .Allowed = true},
        AccessCase{.From = kConsumer, .To = kConsumer, .Direct = false, .Allowed = true},
        AccessCase{.From = kConsumer, .To = kProvider, .Direct = true, .Allowed = true},
        AccessCase{.From = kConsumer, .To = kProvider, .Direct = false, .Allowed = false},
        AccessCase{
            .From = kConsumer,
            .To = kProvider,
            .Direct = true,
            .Allowed = false,
            .FromDlc = false,
            .ToDlc = true,
        },
        AccessCase{
            .From = kConsumer,
            .To = kProvider,
            .Direct = false,
            .Allowed = false,
            .FromDlc = false,
            .ToDlc = true,
            .Location = ReferenceLocation::kExternal,
        },
        AccessCase{
            .From = kConsumer,
            .To = kProvider,
            .Direct = true,
            .Allowed = true,
            .FromDlc = false,
            .ToDlc = true,
            .Location = ReferenceLocation::kExternal,
        },
        AccessCase{.From = kConsumer, .To = kEngine, .Direct = false, .Allowed = true, .FromDlc = true},
        AccessCase{.From = kConsumer, .To = kEnginePlugin, .Direct = true, .Allowed = true, .FromDlc = true},
        AccessCase{.From = kConsumer, .To = kEnginePlugin, .Direct = false, .Allowed = false, .FromDlc = true},
        AccessCase{.From = kConsumer, .To = kGame, .Direct = false, .Allowed = true, .FromDlc = true},
        AccessCase{.From = kConsumer, .To = kProvider, .Direct = true, .Allowed = true, .FromDlc = true},
        AccessCase{.From = kConsumer, .To = kProvider, .Direct = false, .Allowed = false, .FromDlc = true},
        AccessCase{.From = kConsumer, .To = kProvider, .Direct = true, .Allowed = true, .FromDlc = true, .ToDlc = true},
        AccessCase{
            .From = kConsumer,
            .To = kProvider,
            .Direct = false,
            .Allowed = false,
            .FromDlc = true,
            .ToDlc = true,
        },
        AccessCase{.From = kEnginePlugin, .To = kGame, .Direct = true, .Allowed = false, .FromDlc = true},
    };
    const RegistrySource source{.Analysis = {.Key = "/Target/wall.material", .Id = kTarget.Asset}};
    const ProductDeclaration product{.Id = kTarget, .Kind = AssetKind::kMaterial};
    for (std::size_t idx = 0; idx < cases.size(); ++idx)
    {
        const auto& row = cases.at(idx);
        SCOPED_TRACE(idx);
        const std::array direct{AssetDomainDependency{.Target = row.To}};
        const std::array prerequisite{row.To.Id};
        const AssetOwnerPolicy from{
            .Owner = row.From,
            .Dependencies = row.Direct ? std::span{direct} : std::span<const AssetDomainDependency>{},
            .Dlc = row.FromDlc,
        };
        const AssetOwnerPolicy to{.Owner = row.To, .Dlc = row.ToDlc};
        const std::array mounted{
            MountedReferenceTarget{.Product = {.Source = &source, .Declaration = &product}, .Owner = &to},
        };
        const DomainContext context{.SourceOwner = &from, .Mounted = mounted, .RequiredExternal = prerequisite};
        for (const auto load : {ReferenceLoad::kHard, ReferenceLoad::kSoft})
        {
            auto site = ProductSite();
            site.Policy = {.Load = load, .Location = row.Location};
            const auto checked = ValidateReference(site, context);
            EXPECT_EQ(checked.has_value(), row.Allowed);
            if (!checked)
            {
                EXPECT_EQ(checked.error().Category, AssetIssueCategory::kForbiddenReference);
                EXPECT_EQ(checked.error().Location, site.Location);
                EXPECT_EQ(checked.error().Key, site.Key);
            }
        }
    }

    const auto game = WorkspaceRoot() / "Game";
    const auto consumer = WorkspaceRoot() / "Consumer";
    const auto provider = WorkspaceRoot() / "Provider";
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = game, .Owner = std::string(kGame.Id)},
        AssetMount{.VirtualPrefix = "/Consumer", .PhysicalRoot = consumer, .Owner = std::string(kConsumer.Id)},
        AssetMount{.VirtualPrefix = "/Provider", .PhysicalRoot = provider, .Owner = std::string(kProvider.Id)},
    };
    ASSERT_NO_FATAL_FAILURE(WriteMesh(consumer));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(consumer / "World.scene", Scene(SceneNode("00000000000000000000000000000001", "Soft"))));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(provider / "Wall.material", kMaterial));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Wall.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Wall.png.meta", kTextureMeta));
    const std::array direct{AssetDomainDependency{.Target = kProvider}};
    const std::array indirect{AssetDomainDependency{.Target = kGame}};
    const std::array owners{
        AssetOwnerPolicy{.Owner = kGame},
        AssetOwnerPolicy{.Owner = kConsumer, .Dependencies = direct, .Reusable = true},
        AssetOwnerPolicy{.Owner = kProvider, .Dependencies = indirect},
    };
    const AssetDomainInputs inputs{.Owners = owners};
    AssetRegistry registry;
    const auto result = registry.Refresh({.Mounts = mounts, .Analysis = {.Domains = &inputs}});
    ASSERT_TRUE(result.Snapshot);
    EXPECT_TRUE(result.Snapshot->ReferencesChecked());
    ASSERT_EQ(result.Issues.size(), 1U);
    const auto& issue = result.Issues.front();
    EXPECT_EQ(issue.Category, AssetIssueCategory::kForbiddenReference);
    EXPECT_EQ(issue.Key, "/Consumer/world.scene");
    EXPECT_EQ(issue.Location, "/nodes/0/components/0/fields/1/value/json");
    EXPECT_TRUE(issue.Reason.contains("/Consumer/world.scene"));
    EXPECT_TRUE(issue.Reason.contains("/Provider/wall.material"));
    EXPECT_TRUE(issue.Reason.contains("/baseColorTexture"));
    EXPECT_TRUE(issue.Reason.contains("/Game/wall.png"));

    // 仅传递可达时，Plugin 之间仍需要自己的直接声明。
    const std::array viaProvider{AssetDomainDependency{.Target = kProvider}};
    const AssetOwnerPolicy consumerPolicy{.Owner = kConsumer, .Dependencies = viaProvider};
    const std::array viaEnginePlugin{AssetDomainDependency{.Target = kEnginePlugin}};
    const AssetOwnerPolicy providerPolicy{.Owner = kProvider, .Dependencies = viaEnginePlugin};
    const AssetOwnerPolicy enginePluginPolicy{.Owner = kEnginePlugin};
    const std::array engineTarget{
        MountedReferenceTarget{.Product = {.Source = &source, .Declaration = &product}, .Owner = &enginePluginPolicy},
    };
    ASSERT_TRUE(ValidateReference(ProductSite(), {.SourceOwner = &providerPolicy, .Mounted = engineTarget}));
    EXPECT_FALSE(ValidateReference(ProductSite(), {.SourceOwner = &consumerPolicy, .Mounted = engineTarget}));
    const AssetOwnerPolicy reusable{.Owner = kConsumer, .Reusable = true};
    const AssetOwnerPolicy projectOwner{.Owner = kGame};
    const std::array projectTarget{
        MountedReferenceTarget{.Product = {.Source = &source, .Declaration = &product}, .Owner = &projectOwner},
    };
    EXPECT_FALSE(ValidateReference(ProductSite(), {.SourceOwner = &reusable, .Mounted = projectTarget}));
}

TEST_F(AssetDomains, ExternalAndScope)
{
    const RegistrySource source{.Analysis = {.Key = "/Provider/wall.material", .Id = kTarget.Asset}};
    const ProductDeclaration product{.Id = kTarget, .Kind = AssetKind::kMaterial};
    const std::array optional{
        AssetDomainDependency{.Target = kProvider, .Requirement = AssetDependencyRequirement::kOptional},
    };
    const std::array required{AssetDomainDependency{.Target = kProvider}};
    const AssetOwnerPolicy consumer{.Owner = kConsumer, .Dependencies = optional};
    const AssetOwnerPolicy requiredConsumer{.Owner = kConsumer, .Dependencies = required};
    const AssetOwnerPolicy provider{.Owner = kProvider, .Enabled = false};
    const AssetOwnerPolicy enabledProvider{.Owner = kProvider};
    const AssetOwnerPolicy otherProvider{.Owner = {.Domain = AssetDomain::kEnginePlugin, .Id = kProvider.Id}};
    const ExternalProductDeclaration declaration{
        .Id = kTarget,
        .Owner = kProvider,
        .ProviderPluginId = kProvider.Id,
        .Kind = AssetKind::kMaterial,
        .DeclarationKey = "Release/Provider.catalog",
        .Digest = 13,
    };
    const std::array external{&declaration};
    const std::array providers{&provider};
    const std::array duplicateProviders{&provider, &otherProvider};
    const std::array duplicateDeclarations{&declaration, &declaration};
    auto wrongOwner = declaration;
    wrongOwner.Owner.Domain = AssetDomain::kEnginePlugin;
    const std::array wrongOwnerDeclarations{static_cast<const ExternalProductDeclaration*>(&wrongOwner)};
    auto wrongKind = declaration;
    wrongKind.Kind = AssetKind::kMesh;
    const std::array wrongKindDeclarations{static_cast<const ExternalProductDeclaration*>(&wrongKind)};
    auto site = ProductSite();
    site.Policy = {.Load = ReferenceLoad::kSoft, .Location = ReferenceLocation::kExternal};
    DomainContext context{.SourceOwner = &consumer, .External = external, .ExternalProviders = providers};

    const auto check = ValidateReference(site, context);
    ASSERT_TRUE(check);
    const auto* const* resolved = std::get_if<const ExternalProductDeclaration*>(&*check);
    ASSERT_NE(resolved, nullptr);
    EXPECT_EQ(*resolved, &declaration);
    EXPECT_EQ((*resolved)->DeclarationKey, "Release/Provider.catalog");
    EXPECT_EQ((*resolved)->Digest, 13U);

    auto supplement = declaration;
    supplement.Owner = kEngine;
    supplement.Dlc = true;
    const std::array<const ExternalProductDeclaration*, 1> supplements{&supplement};
    const AssetOwnerPolicy projectPolicy{.Owner = kGame};
    const AssetOwnerPolicy enginePolicy{.Owner = kEngine};
    const std::array engineOwners{&enginePolicy};
    EXPECT_TRUE(ValidateReference(site, {.SourceOwner = &projectPolicy,
                                         .External = supplements,
                                         .ExternalOwners = engineOwners,
                                         .ExternalProviders = providers}));
    const AssetOwnerPolicy enginePluginPolicy{.Owner = kEnginePlugin, .Dlc = true};
    supplement.Owner = kGame;
    EXPECT_FALSE(ValidateReference(
        site, {.SourceOwner = &enginePluginPolicy, .External = supplements, .ExternalProviders = providers}));

    context.External = {};
    const auto missing = ValidateReference(site, context);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().Category, AssetIssueCategory::kUnresolvedReference);
    context.External = duplicateDeclarations;
    EXPECT_FALSE(ValidateReference(site, context));
    context.External = external;
    context.ExternalProviders = duplicateProviders;
    EXPECT_FALSE(ValidateReference(site, context));
    context.ExternalProviders = providers;
    context.External = wrongOwnerDeclarations;
    EXPECT_FALSE(ValidateReference(site, context));
    context.External = wrongKindDeclarations;
    const auto wrong = ValidateReference(site, context);
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().Category, AssetIssueCategory::kReferenceKindMismatch);
    context.External = external;
    context.SourceOwner = &requiredConsumer;
    EXPECT_FALSE(ValidateReference(site, context));
    context.ExternalProviders = {};
    EXPECT_FALSE(ValidateReference(site, context));
    context.SourceOwner = &consumer;
    context.ExternalProviders = providers;

    site.Policy.Load = ReferenceLoad::kHard;
    EXPECT_FALSE(ValidateReference(site, context));
    const std::array prerequisite{kProvider.Id};
    context.RequiredExternal = prerequisite;
    EXPECT_TRUE(ValidateReference(site, context));
    site.Policy.Location = ReferenceLocation::kLocal;
    const std::array mounted{
        MountedReferenceTarget{.Product = {.Source = &source, .Declaration = &product}, .Owner = &enabledProvider},
    };
    context.Mounted = mounted;
    EXPECT_FALSE(ValidateReference(site, context));
    site.Policy.Load = ReferenceLoad::kSoft;
    EXPECT_TRUE(ValidateReference(site, context));
    const std::array disabled{MountedReferenceTarget{.Product = mounted.front().Product, .Owner = &provider}};
    context.Mounted = disabled;
    EXPECT_FALSE(ValidateReference(site, context));

    auto restricted = mounted;
    context.Mounted = restricted;
    for (const auto scope : {AssetScope::kEditor, AssetScope::kTool})
    {
        restricted.front().Scope = scope;
        context.SourceScope = AssetScope::kRuntime;
        const auto runtime = ValidateReference(site, context);
        ASSERT_FALSE(runtime);
        EXPECT_EQ(runtime.error().Category, AssetIssueCategory::kReferenceScopeMismatch);
        context.SourceScope = scope;
        EXPECT_TRUE(ValidateReference(site, context));
    }
    site.Policy.Scope = ReferenceScope::kEditorOnly;
    context.SourceScope = AssetScope::kRuntime;
    restricted.front().Scope = AssetScope::kEditor;
    EXPECT_TRUE(ValidateReference(site, context));

    const std::array owners{requiredConsumer, provider, otherProvider};
    const AssetDomainInputs inputs{.Owners = owners};
    AssetRegistry registry;
    const auto result = registry.Refresh({.Analysis = {.Domains = &inputs}});
    EXPECT_TRUE(std::ranges::any_of(
        result.Issues, [](const AssetIssue& issue)
        { return issue.Category == AssetIssueCategory::kInvalidDomain && issue.Key == "provider"; }));
    EXPECT_TRUE(std::ranges::any_of(
        result.Issues, [](const AssetIssue& issue)
        { return issue.Category == AssetIssueCategory::kInvalidDomain && issue.Key == "consumer"; }));

    const auto root = WorkspaceRoot() / "Consumer";
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Consumer", .PhysicalRoot = root, .Owner = std::string(kConsumer.Id)},
    };
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(root / "Wall.material",
                          R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":)"
                          R"({"asset":"00000000000000000000000000005000","load":"Soft","location":"External"}})"));
    constexpr ProductId kTexture{.Asset = {.Low = 0x5000}};
    const std::array deliveryOwners{consumer, provider};
    std::array delivery{declaration};
    delivery.front().Id = kTexture;
    delivery.front().Kind = AssetKind::kTexture;
    const AssetDomainInputs deliveryInputs{.Owners = deliveryOwners, .TrustedExternalProducts = delivery};
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &deliveryInputs}};
    const auto externalOnly = registry.Refresh(request);
    ASSERT_TRUE(externalOnly.Snapshot);
    EXPECT_TRUE(externalOnly.Snapshot->ReferencesChecked());
    EXPECT_TRUE(externalOnly.Issues.empty());
    EXPECT_TRUE(externalOnly.Snapshot->FindProduct(kTexture).empty());
    EXPECT_EQ(externalOnly.Snapshot->FindProductReferencers(kTexture).size(), 1U);

    delivery.front().Kind = AssetKind::kMesh;
    ++delivery.front().Digest;
    const auto changed = registry.Refresh(request);
    ASSERT_EQ(changed.Issues.size(), 1U);
    EXPECT_EQ(changed.Issues.front().Category, AssetIssueCategory::kReferenceKindMismatch);
    EXPECT_EQ(changed.Issues.front().Location, "/baseColorTexture");
}

TEST_F(AssetDomains, PerSite)
{
    const auto consumer = WorkspaceRoot() / "Consumer";
    const auto provider = WorkspaceRoot() / "Provider";
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Consumer", .PhysicalRoot = consumer, .Owner = std::string(kConsumer.Id)},
        AssetMount{.VirtualPrefix = "/Provider", .PhysicalRoot = provider, .Owner = std::string(kProvider.Id)},
    };
    ASSERT_NO_FATAL_FAILURE(WriteMesh(consumer));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(provider / "Wall.material", kMaterial));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(provider / "Wall.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(provider / "Wall.png.meta", kTextureMeta));
    const std::array optional{
        AssetDomainDependency{.Target = kProvider, .Requirement = AssetDependencyRequirement::kOptional},
    };
    const std::array owners{
        AssetOwnerPolicy{.Owner = kConsumer, .Dependencies = optional},
        AssetOwnerPolicy{.Owner = kProvider},
    };
    const AssetDomainInputs inputs{.Owners = owners};
    const auto hard = SceneNode("00000000000000000000000000000001", "Hard");
    const auto soft = SceneNode("00000000000000000000000000000002", "Soft");
    AssetRegistry registry;
    for (const bool reverse : {false, true})
    {
        auto nodes = reverse ? soft : hard;
        nodes += ',';
        nodes += reverse ? hard : soft;
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(consumer / "World.scene", Scene(nodes)));
        const auto result = registry.Refresh({.Mounts = mounts, .Analysis = {.Domains = &inputs}});
        ASSERT_TRUE(result.Snapshot);
        EXPECT_TRUE(result.Snapshot->ReferencesChecked());
        EXPECT_EQ(result.Snapshot->FindProduct(kTarget).size(), 1U);
        EXPECT_EQ(result.Snapshot->FindProductReferencers(kTarget).size(), 2U);
        const auto* world = result.Snapshot->FindSourceAt("/Consumer/world.scene");
        ASSERT_NE(world, nullptr);
        EXPECT_EQ(world->Status, AssetStatus::kInvalid);
        ASSERT_EQ(result.Issues.size(), 1U);
        const auto& issue = result.Issues.front();
        EXPECT_EQ(issue.Category, AssetIssueCategory::kForbiddenReference);
        EXPECT_EQ(issue.Key, "/Consumer/world.scene");
        EXPECT_EQ(issue.Location,
                  reverse ? "/nodes/1/components/0/fields/1/value/json" : "/nodes/0/components/0/fields/1/value/json");
        EXPECT_EQ(issue.RelatedIdentity, decltype(issue.RelatedIdentity){kTarget});
    }
    const auto browse = registry.Refresh({.Mounts = mounts});
    ASSERT_TRUE(browse.Snapshot);
    EXPECT_FALSE(browse.Snapshot->ReferencesChecked());
    EXPECT_EQ(browse.Snapshot->FindProductReferencers(kTarget).size(), 2U);
    EXPECT_TRUE(browse.Issues.empty());
}

TEST_F(AssetDomains, ReusableClosureIncludesAbsentProduct)
{
    const auto consumer = WorkspaceRoot() / "Consumer";
    const auto provider = WorkspaceRoot() / "Provider";
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Consumer", .PhysicalRoot = consumer, .Owner = std::string(kConsumer.Id)},
        AssetMount{.VirtualPrefix = "/Provider", .PhysicalRoot = provider, .Owner = std::string(kProvider.Id)},
    };
    ASSERT_NO_FATAL_FAILURE(WriteMesh(consumer));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(consumer / "World.scene", Scene(SceneNode("00000000000000000000000000000001", "Soft"))));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(provider / "Wall.material",
                          R"({"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":)"
                          R"({"asset":"00000000000000000000000000005000","load":"Soft","location":"External"}})"));
    constexpr ProductId kAbsentTexture{.Asset = {.Low = 0x5000}};
    const std::array declarations{
        ExternalProductDeclaration{
            .Id = kAbsentTexture,
            .Owner = kGame,
            .ProviderPluginId = "release.texture",
            .Kind = AssetKind::kTexture,
            .DeclarationKey = "Release/Textures.catalog",
            .Digest = 24,
        },
    };
    const std::array direct{AssetDomainDependency{.Target = kProvider}};
    std::array owners{
        AssetOwnerPolicy{.Owner = kGame},
        AssetOwnerPolicy{.Owner = kConsumer, .Dependencies = direct},
        AssetOwnerPolicy{.Owner = kProvider},
    };
    const AssetDomainInputs inputs{.Owners = owners, .TrustedExternalProducts = declarations};
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &inputs}};
    AssetRegistry registry;
    const auto ordinary = registry.Refresh(request);
    ASSERT_TRUE(ordinary.Snapshot);
    EXPECT_TRUE(ordinary.Issues.empty());
    EXPECT_TRUE(ordinary.Snapshot->FindProduct(kAbsentTexture).empty());
    EXPECT_EQ(ordinary.Snapshot->FindProductReferencers(kAbsentTexture).size(), 1U);

    owners.at(1).Reusable = true;
    const auto reusable = registry.Refresh(request);
    ASSERT_EQ(reusable.Issues.size(), 1U);
    const auto& issue = reusable.Issues.front();
    EXPECT_EQ(issue.Category, AssetIssueCategory::kForbiddenReference);
    EXPECT_EQ(issue.Key, "/Consumer/world.scene");
    EXPECT_EQ(issue.Location, "/nodes/0/components/0/fields/1/value/json");
    EXPECT_TRUE(issue.Reason.contains("/Provider/wall.material#/baseColorTexture"));
    EXPECT_TRUE(issue.Reason.contains("Release/Textures.catalog"));
}

TEST_F(AssetDomains, HardExternalRequiresActualProvider)
{
    constexpr AssetOwner kProviderA{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-a"};
    constexpr AssetOwner kProviderB{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-b"};
    const AssetOwnerPolicy project{.Owner = kGame};
    const AssetOwnerPolicy engine{.Owner = kEngine};
    const std::array engineOwners{&engine};
    const ExternalProductDeclaration first{
        .Id = kTarget,
        .Owner = kEngine,
        .ProviderPluginId = kProviderA.Id,
        .Kind = AssetKind::kMaterial,
        .Dlc = true,
        .DeclarationKey = "Release/A.catalog",
        .Digest = 25,
    };
    auto second = first;
    second.Id.SubId = 1;
    second.ProviderPluginId = kProviderB.Id;
    second.DeclarationKey = "Release/B.catalog";
    const std::array<const ExternalProductDeclaration*, 1> firstRelease{&first};
    const std::array<const ExternalProductDeclaration*, 1> secondRelease{&second};
    const std::array required{kProviderA.Id};
    auto site = ProductSite();
    site.Policy.Location = ReferenceLocation::kExternal;
    DomainContext context{
        .SourceOwner = &project,
        .External = firstRelease,
        .ExternalOwners = engineOwners,
        .RequiredExternal = required,
    };
    EXPECT_TRUE(ValidateReference(site, context));
    site.Target = second.Id;
    context.External = secondRelease;
    const auto checked = ValidateReference(site, context);
    ASSERT_FALSE(checked);
    EXPECT_EQ(checked.error().Category, AssetIssueCategory::kForbiddenReference);
    EXPECT_TRUE(checked.error().Reason.contains(kProviderB.Id));
    const std::array onlyOriginalOwner{kEngine.Id};
    context.RequiredExternal = onlyOriginalOwner;
    EXPECT_FALSE(ValidateReference(site, context));
}

TEST_F(AssetDomains, MountedDeliveryPreservesOriginalOwner)
{
    constexpr ProductId kSupplement{.Asset = {.Low = 0x5001}};
    constexpr std::string_view kRelease = "engine.release";
    const auto engine = WorkspaceRoot() / "Engine";
    const auto release = WorkspaceRoot() / "Release";
    const auto game = WorkspaceRoot() / "Game";
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = engine, .Owner = std::string(kEngine.Id)},
        AssetMount{
            .VirtualPrefix = "/Release",
            .PhysicalRoot = release,
            .Owner = std::string(kEngine.Id),
            .Delivery = AssetMountDelivery{.ProviderPluginId = std::string(kRelease), .Dlc = true},
        },
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = game, .Owner = std::string(kGame.Id)},
    };
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(engine / "Wall.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(engine / "Wall.png.meta", kTextureMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(release / "Supplement.png", "supplement"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        release / "Supplement.png.meta",
        R"({"version":1,"asset":"00000000000000000000000000005001","importer":"BaseColorTexture","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Wall.material", kMaterial));
    ASSERT_NO_FATAL_FAILURE(
        WriteAssetFixture(game / "Supplement.material",
                          R"({"version":1,"asset":"00000000000000000000000000006001","baseColorTexture":)"
                          R"({"asset":"00000000000000000000000000005001","load":"Soft","location":"External"}})"));
    const std::array owners{AssetOwnerPolicy{.Owner = kEngine}, AssetOwnerPolicy{.Owner = kGame}};
    std::array declarations{
        ExternalProductDeclaration{
            .Id = kSupplement,
            .Owner = kEngine,
            .ProviderPluginId = kRelease,
            .Kind = AssetKind::kTexture,
            .Dlc = true,
            .DeclarationKey = "Release/Engine.catalog",
            .Digest = 26,
        },
    };
    const AssetDomainInputs inputs{.Owners = owners, .TrustedExternalProducts = declarations};
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &inputs}};
    AssetRegistry registry;
    const auto mounted = registry.Refresh(request);
    ASSERT_TRUE(mounted.Snapshot);
    EXPECT_TRUE(mounted.Issues.empty());
    EXPECT_EQ(mounted.Snapshot->FindProduct({.Asset = {.Low = 0x5000}}).size(), 1U);
    EXPECT_EQ(mounted.Snapshot->FindProduct(kSupplement).size(), 1U);
    declarations.front().ProviderPluginId = "engine.other-release";
    const auto wrongProvider = registry.Refresh(request);
    ASSERT_EQ(wrongProvider.Issues.size(), 1U);
    EXPECT_EQ(wrongProvider.Issues.front().Category, AssetIssueCategory::kInvalidExternalDeclaration);
    EXPECT_EQ(wrongProvider.Issues.front().Key, "/Game/supplement.material");
    EXPECT_EQ(wrongProvider.Issues.front().Location, "/baseColorTexture");
}

TEST_F(AssetDomains, DlcDeliveryAccess)
{
    constexpr AssetOwner kReleaseA{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-a"};
    constexpr AssetOwner kReleaseB{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-b"};
    const auto plugin = WorkspaceRoot() / "Plugin";
    const auto first = WorkspaceRoot() / "First";
    const auto second = WorkspaceRoot() / "Second";
    const AssetMountDelivery firstDelivery{.ProviderPluginId = std::string(kReleaseA.Id), .Dlc = true};
    const AssetMountDelivery secondDelivery{.ProviderPluginId = std::string(kReleaseB.Id), .Dlc = true};
    const std::array mounts{
        AssetMount{
            .VirtualPrefix = "/Plugin",
            .PhysicalRoot = plugin,
            .Owner = std::string(kReleaseA.Id),
            .Delivery = firstDelivery,
        },
        AssetMount{
            .VirtualPrefix = "/First",
            .PhysicalRoot = first,
            .Owner = std::string(kEngine.Id),
            .Delivery = firstDelivery,
        },
        AssetMount{
            .VirtualPrefix = "/Second",
            .PhysicalRoot = second,
            .Owner = std::string(kEngine.Id),
            .Delivery = secondDelivery,
        },
    };
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(first / "Wall.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(first / "Wall.png.meta", kTextureMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(second / "Other.png", "supplement"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        second / "Other.png.meta",
        R"({"version":1,"asset":"00000000000000000000000000005001","importer":"BaseColorTexture","settings":{}})"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(plugin / "Wall.material", kMaterial));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        plugin / "Other.material",
        R"({"version":1,"asset":"00000000000000000000000000006001","baseColorTexture":"00000000000000000000000000005001"})"));

    std::array owners{
        AssetOwnerPolicy{.Owner = kReleaseA},
        AssetOwnerPolicy{.Owner = kReleaseB},
        AssetOwnerPolicy{.Owner = kEngine},
    };
    const AssetDomainInputs inputs{.Owners = owners};
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &inputs}};
    AssetRegistry registry;
    const auto expectOtherDenied = [](const RefreshResult& result)
    {
        EXPECT_EQ(result.Issues.size(), 1U);
        if (result.Issues.size() == 1U)
        {
            const auto& issue = result.Issues.front();
            EXPECT_EQ(issue.Category, AssetIssueCategory::kForbiddenReference);
            EXPECT_EQ(issue.Key, "/Plugin/other.material");
            EXPECT_EQ(issue.Location, "/baseColorTexture");
        }
    };

    expectOtherDenied(registry.Refresh(request));
    const std::array originalOwner{AssetDomainDependency{.Target = kEngine}};
    owners.front().Dependencies = originalOwner;
    expectOtherDenied(registry.Refresh(request));
    const std::array actualProvider{AssetDomainDependency{.Target = kReleaseB}};
    owners.front().Dependencies = actualProvider;
    EXPECT_TRUE(registry.Refresh(request).Issues.empty());
    const std::array optionalProvider{
        AssetDomainDependency{.Target = kReleaseB, .Requirement = AssetDependencyRequirement::kOptional},
    };
    owners.front().Dependencies = optionalProvider;
    expectOtherDenied(registry.Refresh(request));
}

TEST_F(AssetDomains, DlcSourceProviderAccess)
{
    constexpr AssetOwner kReleaseA{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-a"};
    constexpr AssetOwner kReleaseB{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-b"};
    constexpr AssetOwner kReleaseC{.Domain = AssetDomain::kEnginePlugin, .Id = "engine.release-c"};
    const auto first = WorkspaceRoot() / "First";
    const auto second = WorkspaceRoot() / "Second";
    const auto third = WorkspaceRoot() / "Third";
    std::array mounts{
        AssetMount{
            .VirtualPrefix = "/First",
            .PhysicalRoot = first,
            .Owner = std::string(kEngine.Id),
            .Delivery = AssetMountDelivery{.ProviderPluginId = std::string(kReleaseA.Id), .Dlc = true},
        },
        AssetMount{
            .VirtualPrefix = "/Second",
            .PhysicalRoot = second,
            .Owner = std::string(kEngine.Id),
            .Delivery = AssetMountDelivery{.ProviderPluginId = std::string(kReleaseB.Id), .Dlc = true},
        },
        AssetMount{
            .VirtualPrefix = "/Third",
            .PhysicalRoot = third,
            .Owner = std::string(kEngine.Id),
            .Delivery = AssetMountDelivery{.ProviderPluginId = std::string(kReleaseC.Id), .Dlc = true},
        },
    };
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(second / "Wall.png", "texture"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(second / "Wall.png.meta", kTextureMeta));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(first / "Wall.material", kMaterial));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(
        third / "Wall.material",
        R"({"version":1,"asset":"00000000000000000000000000006001","baseColorTexture":"00000000000000000000000000005000"})"));

    const std::array direct{AssetDomainDependency{.Target = kReleaseB}};
    std::array owners{
        AssetOwnerPolicy{.Owner = kEngine, .Dependencies = direct},
        AssetOwnerPolicy{.Owner = kReleaseA},
        AssetOwnerPolicy{.Owner = kReleaseB},
        AssetOwnerPolicy{.Owner = kReleaseC},
    };
    const AssetDomainInputs inputs{.Owners = owners};
    const ScanRequest request{.Mounts = mounts, .Analysis = {.Domains = &inputs}};
    AssetRegistry registry;
    const auto engineDependency = registry.Refresh(request);
    EXPECT_EQ(engineDependency.Issues.size(), 2U);
    for (const auto& issue : engineDependency.Issues)
    {
        EXPECT_EQ(issue.Category, AssetIssueCategory::kForbiddenReference);
        EXPECT_EQ(issue.Location, "/baseColorTexture");
    }
    owners.front().Dependencies = {};
    owners.at(1).Dependencies = direct;
    const auto providerDependency = registry.Refresh(request);
    ASSERT_TRUE(providerDependency.Snapshot);
    ASSERT_EQ(providerDependency.Issues.size(), 1U);
    EXPECT_EQ(providerDependency.Issues.front().Key, "/Third/wall.material");
    EXPECT_EQ(providerDependency.Issues.front().Category, AssetIssueCategory::kForbiddenReference);
    const auto* firstSource = providerDependency.Snapshot->FindSourceAt("/First/wall.material");
    ASSERT_NE(firstSource, nullptr);
    EXPECT_EQ(firstSource->Status, AssetStatus::kValid);

    mounts.at(1).Owner = kReleaseB.Id;
    const auto originalOwnerDenied = registry.Refresh(request);
    ASSERT_EQ(originalOwnerDenied.Issues.size(), 2U);
    EXPECT_EQ(originalOwnerDenied.Issues.front().Key, "/First/wall.material");
    EXPECT_EQ(originalOwnerDenied.Issues.front().Category, AssetIssueCategory::kForbiddenReference);
}
} // namespace
} // namespace pg::asset_tools::test
