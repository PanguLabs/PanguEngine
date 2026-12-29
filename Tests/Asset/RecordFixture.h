#pragma once
#include "AssetFixture.h"
#include "Fixtures/LoaderProvider.h"

#include <AssetIdentityTypes.h>
#include <AssetLoaderBridge.h>
#include <AssetSource.h>
#include <Deployment/AssetSourceAdapter.h>
#include <Deployment/CatalogSet.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <IoDispatcher.h>
#include <LoaderRegistry.h>
#include <LogTypes.h>
#include <ModuleManager.h>
#include <TaskScheduler.h>
#include <array>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <utility>

namespace pg::asset::test
{
struct RecordFixture : testing::Test
{
    engine::EngineHost Host;
    Bundle Files;
    std::unique_ptr<AssetSource> Source;
    std::unique_ptr<task::TaskScheduler> Tasks;
    std::unique_ptr<IoDispatcher> Io;
    std::shared_ptr<LoaderRegistry> Loaders;
    ProductId Main;
    ProductId One;
    ProductId Three;

protected:
    void Start(bool sharedChild = false, bool texture = false,
               const std::function<void(deployment::DeploymentView&)>& adjust = {})
    {
#ifdef PG_LOADER_PROVIDER_PATH
        const module::ModuleLoadCandidate provider =
            module::SharedModuleCandidate{.ExpectedId = kLoaderProviderId, .Path = PG_LOADER_PROVIDER_PATH};
#else
        const module::ModuleLoadCandidate provider = module::StaticModuleCandidate{QueryLoaderProvider};
#endif
        const std::array modules{provider};
        engine::HostStartupConfig config;
        config.Modules = modules;
        config.Logging.Enabled = log::OutputMask::kNone;
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.Start(config, report));
        auto registry = app::BuildLoaderRegistry(Host);
        ASSERT_TRUE(registry);
        Loaders = std::make_shared<LoaderRegistry>(std::move(*registry));
        auto view = Files.Open();
        ASSERT_TRUE(view);
        for (auto& [key, product] : view->Index.Products)
        {
            product.Product.Kind = "Sample";
            for (auto& edge : product.Product.Dependencies)
            {
                edge.Kind = "Sample";
            }
        }
        if (texture)
        {
            view->Index.Products.at({.Asset = kMainKey.Asset, .SubId = 3}).Product.Kind = "Texture";
        }
        if (sharedChild)
        {
            view->Index.Products.at({.Asset = kMainKey.Asset, .SubId = 3}).Product.Dependencies =
                view->Index.Products.at(kMainKey).Product.Dependencies;
        }
        view->Entry.Install.ExternalProducts.at(kExternalKey).Kind = "Sample";
        view->Index.Blocks.erase({.Owner = deployment::Package{}, .Kind = deployment::BlockKind::kInputIndex});
        if (adjust)
        {
            adjust(*view);
        }
        auto source = deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*view)));
        ASSERT_TRUE(source);
        Source = std::make_unique<AssetSource>(std::move(*source));
        Main = Source->FindKey("/Game/Action.input")->Id;
        One = {.Asset = Main.Asset, .SubId = 1};
        Three = {.Asset = Main.Asset, .SubId = 3};

        auto tasks = task::TaskScheduler::Create({.Workers = 1, .Capacity = 2});
        ASSERT_TRUE(tasks);
        Tasks = std::move(*tasks);
        auto io = IoDispatcher::Create(*Tasks, {.Operations = 1, .Waiters = 2, .ByteLimit = 16});
        ASSERT_TRUE(io);
        Io = std::move(*io);
    }
};
} // namespace pg::asset::test
