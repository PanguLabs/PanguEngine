#include "AssetFixture.h"

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetModule.h>
#include <AssetSource.h>
#include <AssetSourceAccess.h>
#include <ContentSha256.h>
#include <Deployment/AssetSourceAdapter.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <FoundationModule.h>
#include <ModuleBuiltin.h>
#include <TaskModule.h>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <memory>
#include <string>
#include <system_error>
#include <utility>

namespace pg::asset::test
{
namespace
{
using deployment::MakeAssetSource;
using detail::AssetSourceAccess;
namespace fs = std::filesystem;

constexpr ProductId kMain = []
{
    ProductId id;
    id.Asset.Bytes.front() = std::byte{0xab};
    id.Asset.Bytes.back() = std::byte{1};
    return id;
}();
constexpr ChunkId kMainChunk{.Owner = kMain, .Kind = ChunkKind::kMain};
constexpr ChunkId kIndexChunk{.Owner = Package{}, .Kind = ChunkKind::kInputIndex};

void WriteRoot(const Bundle& bundle, const fs::path& root)
{
    for (const auto& [name, bytes] : bundle.Pack->Files)
    {
        std::error_code error;
        fs::create_directories((root / name).parent_path(), error);
        ASSERT_FALSE(error);
        std::ofstream output{root / name, std::ios::binary};
        for (const auto byte : bytes)
        {
            output.put(static_cast<char>(byte));
        }
        output.close();
        ASSERT_TRUE(output);
    }
}

TEST(AssetSource, PinnedRoots)
{
    const Bundle bundle;
    ASSERT_TRUE(bundle.Open());
    ASSERT_NO_FATAL_FAILURE(WriteRoot(bundle, "RootA"));
    bundle.Pack->Files["CompiledAssets/Products/main"] = AsBytes("fake");
    ASSERT_NO_FATAL_FAILURE(WriteRoot(bundle, "RootB"));
    auto rootA = deployment::OpenFiles("RootA");
    auto rootB = deployment::OpenFiles("RootB");
    ASSERT_TRUE(rootA && rootB);
    auto viewA = deployment::OpenDeployment(std::move(*rootA), kIdentity, deployment::Layout::kBundle);
    ASSERT_TRUE(viewA);
    auto sourceA = MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*viewA)));
    ASSERT_TRUE(sourceA);
    auto viewB = deployment::OpenDeployment(std::move(*rootB), kIdentity, deployment::Layout::kBundle);
    ASSERT_TRUE(viewB);
    const auto sharedB = std::make_shared<deployment::DeploymentView>(std::move(*viewB));
    auto sourceB = MakeAssetSource(sharedB);
    ASSERT_TRUE(sourceB);
    const auto copy = *sourceA;
    EXPECT_EQ(AssetSourceAccess::Batch(copy), AssetSourceAccess::Batch(*sourceA));
    EXPECT_NE(AssetSourceAccess::Batch(*sourceA), AssetSourceAccess::Batch(*sourceB));
    EXPECT_EQ(AssetSourceAccess::ReadStored(copy, kMainChunk, 4), AsBytes("main"));
    EXPECT_EQ(AssetSourceAccess::ReadStored(*sourceB, kMainChunk, 4), AsBytes("fake"));
    EXPECT_FALSE(deployment::ReadBlock(*sharedB, {.Owner = kMainKey, .Kind = deployment::BlockKind::kMain}));
}

TEST(AssetSource, PackageIndex)
{
    const Bundle bundle{true};
    auto view = bundle.Open();
    ASSERT_TRUE(view);
    auto source = MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    EXPECT_EQ(bundle.Pack->Reads.size(), 3U);
    EXPECT_EQ(bundle.Pack->Reads["CompiledAssets/Domains/1/Input/Index.json"], 0U);
    EXPECT_NE(kMainChunk, kIndexChunk);
    const auto* info = source->FindChunk(kIndexChunk);
    ASSERT_NE(info, nullptr);
    EXPECT_EQ(info->Size, 5U);
    EXPECT_EQ(info->Sha256, ContentSha256(AsBytes("index")));
    EXPECT_EQ(AssetSourceAccess::ReadStored(*source, kIndexChunk, 5), AsBytes("index"));
    EXPECT_EQ(AssetSourceAccess::ReadStored(*source, kMainChunk, 4), AsBytes("main"));
    EXPECT_FALSE(AssetSourceAccess::ReadStored(*source, kMainChunk, 3));
    EXPECT_FALSE(AssetSourceAccess::ReadStored(*source, {.Owner = kMain, .Kind = ChunkKind::kInputIndex}, 5));
    EXPECT_EQ(bundle.Pack->Reads["Current.json"], 1U);
    EXPECT_EQ(bundle.Pack->Reads["CompiledAssets/Domains/1/Input/Index.json"], 1U);
}

TEST(AssetSource, ProductsAndPolicies)
{
    auto view = Bundle{}.Open();
    ASSERT_TRUE(view);
    auto source = MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
    ASSERT_TRUE(source);
    const auto* main = source->FindProduct(kMain);
    ASSERT_NE(main, nullptr);
    EXPECT_EQ(main->Kind, "InputMapping");
    EXPECT_EQ(main->Encoding, "Recipe");
    EXPECT_EQ(main->EncodingVersion, 2U);
    EXPECT_EQ(main->Owner, "Project");
    EXPECT_EQ(main->Provider, "Project");
    EXPECT_EQ(main->Key, "/Game/Action.input");
    EXPECT_EQ(source->FindKey("/gAme/AcTion.INPUT"), main);
    EXPECT_EQ(source->FindKey("/Game//Action.input"), nullptr);
    EXPECT_EQ(source->FindProduct({kMain.Asset, 2}), nullptr);
    ASSERT_NE(source->FindProduct({kMain.Asset, 3}), nullptr);
    EXPECT_EQ(source->FindProduct({kMain.Asset, 3})->Id.SubId, 3U);
    ASSERT_EQ(main->Dependencies.size(), 4U);
    const auto& first = main->Dependencies.front();
    EXPECT_EQ(first.Id, (ProductId{kMain.Asset, 1}));
    EXPECT_EQ(first.Load, LoadPolicy::kHard);
    EXPECT_EQ(first.Location, LocationPolicy::kLocal);
    EXPECT_EQ(first.Scope, ReferenceScope::kRuntime);
    EXPECT_EQ(main->Dependencies.at(1).Load, LoadPolicy::kSoft);
    EXPECT_EQ(main->Dependencies.at(2).Ordinal, 2U);
    EXPECT_EQ(main->Dependencies.at(2).Id, first.Id);
    const auto& last = main->Dependencies.back();
    EXPECT_EQ(last.Location, LocationPolicy::kExternal);
    EXPECT_EQ(last.Provider, "extra");
    EXPECT_EQ(source->FindProduct(last.Id), nullptr);
    const auto* declaration = source->FindExternal(last.Id);
    ASSERT_NE(declaration, nullptr);
    EXPECT_FALSE(declaration->Installed);
    EXPECT_FALSE(declaration->Required);
    EXPECT_EQ(declaration->Owner, "ProjectPlugin/extra");
    EXPECT_EQ(declaration->Kind, last.Kind);
}

TEST(AssetSource, InvalidProjection)
{
    EXPECT_FALSE(MakeAssetSource(nullptr));
    auto opened = Bundle{}.Open();
    ASSERT_TRUE(opened);
    const auto view = std::make_shared<deployment::DeploymentView>(std::move(*opened));
    auto& block = view->Index.Blocks.begin()->second;
    const auto ordinal = block.CatalogOrdinal;
    block.CatalogOrdinal = view->Entry.Catalogs.size();
    EXPECT_FALSE(MakeAssetSource(view));
    block.CatalogOrdinal = ordinal;
    auto& product = view->Index.Products.at(kMainKey).Product;
    product.Id.Asset = std::string(32, '0');
    EXPECT_FALSE(MakeAssetSource(view));
    product.Id = kMainKey;
    auto& owner = view->Entry.Install.Owners.at("Project");
    owner.Enabled = false;
    EXPECT_FALSE(MakeAssetSource(view));
    owner.Enabled = true;
    auto& external = product.Dependencies.back();
    external.Id.Asset = std::string(32, '0');
    EXPECT_FALSE(MakeAssetSource(view));
    external.Id = kExternalKey;
    external.Load = "Hard";
    auto missing = MakeAssetSource(view);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error(), MakeAssetError(AssetError::kMissingProvider));
    external.Load = "Soft";
    view->Entry.Install.ExternalProducts.at(kExternalKey).Required = true;
    EXPECT_FALSE(MakeAssetSource(view));
    view->Entry.Install.ExternalProducts.at(kExternalKey).Required = false;
    auto& installed = view->Entry.Install.ExternalProducts[kMainKey];
    installed = {.Owner = "Project", .Provider = "different", .Kind = product.Kind};
    EXPECT_FALSE(MakeAssetSource(view));
    installed.Provider = "Project";
    const auto installedSource = MakeAssetSource(view);
    ASSERT_TRUE(installedSource);
    ASSERT_NE(installedSource->FindExternal(kMain), nullptr);
    EXPECT_TRUE(installedSource->FindExternal(kMain)->Installed);
    ASSERT_TRUE(MakeAssetSource(view));
    view->Index.Blocks.emplace(deployment::BlockKey{.Owner = kMainKey, .Ordinal = 1}, block);
    EXPECT_FALSE(MakeAssetSource(view));
}

TEST(AssetSource, OwnsBackend)
{
    std::weak_ptr<PackageFiles> backend;
    {
        Bundle bundle;
        backend = bundle.Pack;
        auto opened = bundle.Open();
        ASSERT_TRUE(opened);
        auto view = std::make_shared<deployment::DeploymentView>(std::move(*opened));
        const auto first = MakeAssetSource(view);
        const auto second = MakeAssetSource(view);
        ASSERT_TRUE(first && second);
        EXPECT_NE(AssetSourceAccess::Batch(*first), AssetSourceAccess::Batch(*second));
        view->Index.Products.clear();
        view.reset();
        bundle.Pack.reset();
        EXPECT_FALSE(backend.expired());
        EXPECT_NE(first->FindProduct(kMain), nullptr);
        EXPECT_EQ(AssetSourceAccess::ReadStored(*first, kMainChunk, 4), AsBytes("main"));
    }
    EXPECT_TRUE(backend.expired());
}

TEST(AssetSource, NoReverseLink)
{
    const auto* definition = QueryAssetModule();
    ASSERT_NE(definition, nullptr);
    EXPECT_EQ(definition->Descriptor.Id, kAssetModuleId);
    for (const auto& dependency : definition->Descriptor.Dependencies)
    {
        EXPECT_TRUE(dependency.Id == module::kFoundationModuleId || dependency.Id == module::kModuleRuntimeModuleId ||
                    dependency.Id == task::kTaskModuleId);
    }
}
} // namespace
} // namespace pg::asset::test
